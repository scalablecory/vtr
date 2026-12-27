#include "paste.hpp"

#include <cstddef>
#include <optional>

#include <vtr/charconv/hex.hpp>

#include "color_text.hpp"
#include "names.hpp"

namespace studio {

namespace {
struct token {
  enum class kind { end, word, number, text, mark, directive };
  kind what = kind::end;
  std::string_view text{};
  int line = 1;
};

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }
constexpr bool is_word(char c) noexcept {
  return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

// The pieces of C++ that a snippet has, one after the other.
class pieces {
public:
  explicit pieces(std::string_view text) noexcept : rest_(text) {}

  token next() noexcept {
    skip();
    token out{.line = line_};
    if (rest_.empty())
      return out;
    std::size_t length = 1;
    const char first = rest_[0];
    if (first == '#') {
      out.what = token::kind::directive;
      length = end_of_line();
    } else if (is_word(first)) {
      out.what = is_digit(first) ? token::kind::number : token::kind::word;
      while (length < rest_.size() &&
             (is_word(rest_[length]) || (is_digit(first) && rest_[length] == '.')))
        ++length;
    } else if (first == '"') {
      const std::size_t end = rest_.find_first_of("\"\n", 1);
      if (end != std::string_view::npos && rest_[end] == '"') {
        out.what = token::kind::text;
        length = end + 1;
      } else {
        out.what = token::kind::mark;
      }
    } else {
      out.what = token::kind::mark;
      if (rest_.starts_with("::"))
        length = 2;
    }
    out.text = rest_.substr(0, length);
    rest_.remove_prefix(length);
    return out;
  }

private:
  std::size_t end_of_line() const noexcept {
    const std::size_t at = rest_.find('\n');
    return at == std::string_view::npos ? rest_.size() : at;
  }
  // Spaces and comments. A comment that does not end goes to the end of the text.
  void skip() noexcept {
    while (!rest_.empty()) {
      std::size_t length = 0;
      if (rest_.starts_with("//")) {
        length = end_of_line();
      } else if (rest_.starts_with("/*")) {
        const std::size_t end = rest_.find("*/", 2);
        length = end == std::string_view::npos ? rest_.size() : end + 2;
      } else if (const char c = rest_[0]; c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        length = 1;
      } else {
        return;
      }
      for (const char c : rest_.substr(0, length))
        line_ += c == '\n' ? 1 : 0;
      rest_.remove_prefix(length);
    }
  }

  std::string_view rest_;
  int line_ = 1;
};

using part_text = theme::bounded_text<96>;

// Each step returns false once something does not fit; the first reason stays.
class reader {
public:
  explicit reader(std::string_view text) noexcept : from_(text) { advance(); }

  pasted read() noexcept {
    while (out_.why.length == 0 && now_.what != token::kind::end)
      declaration();
    if (out_.why.length == 0)
      finish();
    return out_;
  }

private:
  void advance() noexcept { now_ = from_.next(); }

  bool refuse(std::string_view first, std::string_view quoted = {},
              std::string_view last = {}) noexcept {
    if (out_.why.length != 0)
      return false;
    out_.line = now_.line;
    out_.why.add(first);
    if (!quoted.empty())
      quote(quoted);
    out_.why.add(last);
    return false;
  }
  // The start of a text, when all of it can be shown.
  void quote(std::string_view text) noexcept {
    constexpr std::size_t most = 32;
    for (const char c : text)
      if (c < ' ' || c > '~') {
        out_.why.add("a character that no snippet has");
        return;
      }
    out_.why.add("'").add(text.substr(0, most)).add(text.size() > most ? "...'" : "'");
  }
  // `wanted` is what should be here: C++ itself when `exact`, or words for it.
  bool refuse_here(std::string_view wanted, bool exact = false) noexcept {
    if (out_.why.length != 0)
      return false;
    const bool ends = now_.what == token::kind::end;
    refuse(ends ? "The snippet ends here, without " : "Here should be ");
    if (exact)
      quote(wanted);
    else
      out_.why.add(wanted);
    if (!ends) {
      out_.why.add(", not ");
      quote(now_.text);
    }
    out_.why.add(".");
    return false;
  }

  bool is(std::string_view text) const noexcept {
    return now_.text == text && now_.what != token::kind::text;
  }
  bool eat(std::string_view text) noexcept {
    if (!is(text))
      return false;
    advance();
    return true;
  }
  template <class... Texts>
  bool need(Texts... texts) noexcept {
    return ((eat(texts) || refuse_here(texts, true)) && ...);
  }
  // Any name, or `known` once there is one.
  bool name(std::string_view& known) noexcept {
    if (!known.empty())
      return need(known);
    if (now_.what != token::kind::word)
      return refuse_here("a name");
    known = now_.text;
    advance();
    return true;
  }
  // 0x and exactly so many digits.
  std::optional<std::uint32_t> code(std::size_t digits) noexcept {
    std::string_view text = now_.text;
    if (now_.what == token::kind::number && (text.starts_with("0x") || text.starts_with("0X"))) {
      text.remove_prefix(2);
      if (text.size() == digits)
        if (const auto value = vtr::charconv::hex_to_integer<std::uint32_t>(text)) {
          advance();
          return *value;
        }
    }
    refuse_here(digits == 6 ? "a color like 0x6d28d9" : "a fingerprint of 8 digits");
    return std::nullopt;
  }
  // 0x6d28d9, or what color_after_theme takes.
  std::optional<theme::given_color> color() noexcept {
    if (eat("theme"))
      return need("::") ? color_after_theme() : std::nullopt;
    const auto digits = code(6);
    return digits ? std::optional<theme::given_color>(*digits) : std::nullopt;
  }
  // oklch(0.70165, 0.22602, 158.12), p3(0x00c26e) or rec2020(0x20c04a).
  std::optional<theme::given_color> color_after_theme() noexcept {
    theme::bounded_text<96> text;
    text.add("theme::").add(now_.text).add("(");
    const bool six = is("p3") || is("rec2020");
    if (!six && !is("oklch")) {
      refuse_here("oklch, p3 or rec2020");
      return std::nullopt;
    }
    advance();
    if (!need("("))
      return std::nullopt;
    for (int i = 0; i < (six ? 1 : 3); ++i) {
      if (i > 0 && !need(","))
        return std::nullopt;
      constexpr std::size_t longest = 24;
      if (now_.what != token::kind::number || now_.text.size() > longest) {
        refuse_here("a number");
        return std::nullopt;
      }
      text.add(i > 0 ? "," : "").add(now_.text);
      advance();
    }
    const auto value = read_color(text.add(")"));
    if (!is(")") || !value) {
      if (is(")"))
        refuse("No screen has this color.");
      else
        refuse_here(")", true);
      return std::nullopt;
    }
    advance();
    return value;
  }
  static void add_code(part_text& out, std::uint32_t value, std::size_t digits) noexcept {
    char buffer[8]{};
    out.add({buffer, vtr::charconv::format_hex(value, buffer, digits)});
  }
  // A role as a link has it: text_soft is text-soft.
  bool role(part_text& out) noexcept {
    const token at = now_;
    if (at.what != token::kind::word)
      return refuse_here("a part, such as accent");
    char text[24]{};
    std::size_t length = 0;
    for (const char c : at.text) {
      if (length == sizeof text)
        break;
      text[length++] = c == '_' ? '-' : c;
    }
    const std::string_view named(text, length);
    if (at.text.size() > sizeof text ||
        !(find_role(named) != nullptr || named == series.name ||
          named == theme::roles::brand.name || named == theme::roles::partner.name ||
          named == theme::roles::other_partner.name))
      return refuse("The studio has no part named ", at.text, ".");
    out.add(named);
    advance();
    return true;
  }
  // Hands a part to the rules of a link. What they refuse is a repetition, or one too many.
  bool take(std::string_view part, std::string_view otherwise, int line) noexcept {
    if (studio::take_part(out_.read, part))
      return true;
    refuse(otherwise);
    out_.line = line;
    return false;
  }

  bool declaration() noexcept {
    if (now_.what == token::kind::directive) {
      if (!now_.text.starts_with("#include") && !now_.text.starts_with("#pragma once"))
        return refuse("No snippet has ", now_.text, ".");
      advance();
      return true;
    }
    if (eat("namespace"))
      return need("theme", "=", "vtr", "::", "theme", ";");
    if (eat("using"))
      return need("namespace", "theme", "::", "roles", ";");
    if (is(":") || is("@"))
      return refuse("This is a style sheet. The studio reads the C++ that it wrote.");
    (void)eat("inline");
    if (!eat("constexpr"))
      return refuse("The studio's C++ has no ", now_.text, " here.");
    if (eat("auto"))
      return recipe();
    if (!need("theme", "::"))
      return false;
    if (eat("role_set"))
      return chart_set();
    std::string_view colors;
    if (look_.empty())
      return refuse("The theme has to come first: a line with theme::from(...).");
    return need("checked", "<", look_, ">") && name(colors) && need(";");
  }

  bool chart_set() noexcept {
    const int line = now_.line;
    if (!need("series", "{"))
      return false;
    if (now_.text != "\"series\"")
      return refuse_here("\"series\"", true);
    advance();
    if (!need(","))
      return false;
    if (now_.what != token::kind::number || now_.text.size() != 1 ||
        now_.text[0] < '0' + fewest_series || now_.text[0] > '0' + most_series)
      return refuse_here("a number from 2 to 8");
    part_text part;
    part.add("series=").add(now_.text);
    advance();
    return need("}", ";") && take(part.view(), "This theme has its chart colors already.", line);
  }

  bool recipe() noexcept {
    if (!look_.empty())
      return refuse("This is a second theme: the studio takes one.");
    if (!name(look_) || !need("=", "theme", "::", "from", "("))
      return false;
    const auto seed = color();
    if (!seed || !need(")"))
      return false;
    out_.read.what.look = theme::from(*seed);
    while (!is(";"))
      if (!eat("."))
        return refuse_here("a call like .with(...), or ';'");
      else if (!call())
        return false;
    advance();
    return true;
  }

  bool call() noexcept {
    const token at = now_;
    if (at.what != token::kind::word)
      return refuse_here("a call");
    for (const auto& [name, read] : calls)
      if (at.text == name) {
        advance();
        return need("(") && (this->*read)(at.line) && need(")");
      }
    return refuse("The studio cannot show ", at.text, ", so it does not take it.");
  }

  bool partner(int line) noexcept {
    constexpr std::string_view twice = "This theme has its second color already.";
    const bool named = eat("theme");
    if (named && !need("::"))
      return false;
    if (!named || !is("harmony")) {
      const auto second = named ? color_after_theme() : color();
      return second && take(part_text().add("second=").add(as_address(*second)), twice, line);
    }
    if (!need("harmony", "::"))
      return false;
    const std::string_view known[][2] = {{"analogous", "harmony=analogous"},
                                         {"triad", "harmony=triad"},
                                         {"complement", "harmony=opposite"}};
    for (const auto& [name, as_part] : known)
      if (eat(name))
        return take(as_part, twice, line);
    return refuse_here("analogous, triad or complement");
  }
  // third() or third(COLOR).
  bool third(int line) noexcept {
    constexpr std::string_view twice = "This theme has its third color already.";
    if (is(")"))
      return take("third=found", twice, line);
    const auto own = color();
    return own && take(part_text().add("third=").add(as_address(*own)), twice, line);
  }
  bool contrast(int line) noexcept {
    return need("theme", "::", "level", "::", "high") &&
           take("contrast=high", "The contrast is set already.", line);
  }
  bool with(int line) noexcept {
    part_text part;
    if (eat("theme")) {
      if (!need("::"))
        return false;
      if (!is("light") && !is("dark"))
        return refuse_here("light or dark");
      part.add(now_.text).add(".");
      advance();
      if (!need(","))
        return false;
    } else {
      part.add("both.");
    }
    if (!role(part) || !need(","))
      return false;
    const auto value = color();
    if (!value)
      return false;
    return take(part.add("=").add(as_address(*value)),
                "This part cannot have this color: it has one already, or the "
                "theme is full.",
                line);
  }
  bool add(int) noexcept {
    if (out_.read.what.charted == 0 || has_chart_)
      return refuse("The studio adds one set, series, that is declared above the theme.");
    has_chart_ = true;
    return need("series", ",", "theme", "::", "distinct", "(", ")", ".", "clear_of", "(", "{",
                "success", ",", "warning", ",", "danger", ",", "info", "}", ")", ".") &&
           need("readable_on", "(", "surface", ",", "theme", "::", "for_marks", ")");
  }
  bool exempt(int line) noexcept {
    part_text part;
    part.add("leave=");
    if (!role(part) || !need(","))
      return false;
    part.add(".");
    return role(part) &&
           take(part.view(), "This pair is there already, or the theme is full.", line);
  }
  bool expect(int line) noexcept {
    const auto made = code(8);
    if (!made)
      return false;
    part_text part;
    part.add("made=");
    add_code(part, *made, 8);
    return take("pin=1", "The fingerprint is there already.", line) &&
           take(part.view(), "This is no fingerprint.", line);
  }

  void finish() noexcept {
    if (look_.empty())
      refuse("There is no theme here: it begins with theme::from(...).");
    else if (out_.read.what.charted != 0 && !has_chart_)
      refuse("The chart's colors, series, are not added to the theme.");
    else if (studio::leaves_no_set(out_.read.what))
      refuse("A pair names series, and the theme has no such colors.");
    else if (studio::finds_no_third(out_.read.what))
      refuse("This harmony, complement, has no third color to find: .third(0x...) gives one.");
    else if (studio::names_no_third(out_.read.what))
      refuse("A line names the third color, and the theme has none: it needs .third().");
  }

  struct known_call {
    std::string_view name;
    bool (reader::*read)(int line) noexcept;
  };
  static const known_call calls[7];

  pieces from_;
  token now_{};
  pasted out_{};
  std::string_view look_{};
  bool has_chart_ = false; // the set was added to the recipe
};

constinit const reader::known_call reader::calls[7] = {
    {"partner", &reader::partner}, {"third", &reader::third}, {"contrast", &reader::contrast},
    {"with", &reader::with},       {"add", &reader::add},     {"exempt", &reader::exempt},
    {"expect", &reader::expect}};
} // namespace

pasted read_snippet(std::string_view text) noexcept { return reader(text).read(); }

} // namespace studio
