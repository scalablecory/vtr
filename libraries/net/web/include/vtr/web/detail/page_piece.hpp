// Reads a piece of HTML while the program is compiled: where each {name} stands in it, and
// whether something may be put in there (page.hpp says what is written at each place).
//
// The states are those of the HTML standard's tokenizer (WHATWG, 13.2.5), as far as a piece
// may use them. What a browser would mend, or read in two ways, is a fault wherever it could
// move a name to another place: so the place found here is the one that a browser finds.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/web/detail/page_address.hpp>
#include <vtr/web/detail/page_fault.hpp>
#include <vtr/web/detail/pattern.hpp>

namespace vtr::web::detail {

// Where a {name} stands, which decides how its value is written.
enum class page_place : std::uint8_t {
  text,          // between tags, or in a title or a textarea
  attribute,     // in an attribute with quotes
  truth,         // the same in aria-... and data-..., where a bool is a word too
  boolean,       // the whole value of an attribute that is there or is not
  word,          // in an address: a part of a segment, of the query or of the fragment
  whole_segment, // in an address: all that stands between two '/'
};

// What an attribute's value is to a browser.
enum class page_attribute : std::uint8_t {
  words,
  truth,
  boolean,
  address,
  script, // or a style, several addresses, a page of its own: no text is safe in it
};

constexpr bool is_page_space(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}
constexpr char page_lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}
constexpr bool is_page_letter(char c) noexcept {
  return page_lower(c) >= 'a' && page_lower(c) <= 'z';
}
// Whether `text` begins with `word`, which is in small letters, in letters of either size.
constexpr bool begins_with_word(std::string_view text, std::string_view word) noexcept {
  if (text.size() < word.size())
    return false;
  for (std::size_t i = 0; i < word.size(); ++i)
    if (page_lower(text[i]) != word[i])
      return false;
  return true;
}
constexpr bool is_word(std::string_view text, std::string_view word) noexcept {
  return text.size() == word.size() && begins_with_word(text, word);
}
template <std::size_t N>
constexpr bool is_one_of(std::string_view text, const std::string_view (&words)[N]) noexcept {
  for (const std::string_view word : words)
    if (is_word(text, word))
      return true;
  return false;
}

constexpr page_attribute attribute_of(std::string_view name) noexcept {
  // HTML's index of attributes gives these as "Boolean attribute", and `hidden` is as good as one.
  constexpr std::string_view booleans[] = {
      "allowfullscreen", "async",    "autofocus", "autoplay",   "checked",
      "controls",        "default",  "defer",     "disabled",   "formnovalidate",
      "hidden",          "inert",    "ismap",     "itemscope",  "loop",
      "multiple",        "muted",    "nomodule",  "novalidate", "open",
      "playsinline",     "readonly", "required",  "reversed",   "selected"};
  // The index gives these as a URL, or older pages and SVG have them as one.
  constexpr std::string_view addresses[] = {
      "action",   "archive",  "background", "cite",       "classid", "codebase",
      "data",     "dynsrc",   "formaction", "href",       "icon",    "itemid",
      "itemtype", "longdesc", "lowsrc",     "manifest",   "ping",    "poster",
      "profile",  "src",      "usemap",     "xlink:href", "xml:base"};
  constexpr std::string_view scripts[] = {"imagesrcset", "srcdoc", "srcset", "style"};
  if (begins_with_word(name, "on") || is_one_of(name, scripts))
    return page_attribute::script;
  if (is_one_of(name, addresses))
    return page_attribute::address;
  if (is_one_of(name, booleans))
    return page_attribute::boolean;
  if (begins_with_word(name, "aria-") || begins_with_word(name, "data-"))
    return page_attribute::truth;
  return page_attribute::words;
}

// What a piece is written as: `text`, cut at each value. The literal before value i is
// parts[i]'s, and what is left behind the last value is parts[count]'s. A boolean's
// ` checked=""` stands between its part's literal and the next one's.
template <std::size_t N>
struct page_piece {
  struct part {
    std::uint16_t from = 0, size = 0;         // the literal, in `text`
    std::uint16_t name_at = 0, name_size = 0; // in the piece as the program has it
    page_place place = page_place::text;
  };
  char text[N]{};
  std::size_t size = 0;
  part parts[N / 3 + 1]{};
  std::size_t count = 0;
  page_fault fault = page_fault::none;
  std::size_t fault_at = 0, fault_size = 0; // in the piece as the program has it
};

// Reads one piece. Every function that may find a fault says whether it found none.
template <std::size_t N>
class page_reader {
public:
  static constexpr page_piece<N> read(const fixed_string<N>& html) noexcept {
    page_reader all(html.view());
    if (N > 0xffff)
      (void)all.fail(page_fault::too_long, 0, 0);
    else if (all.content({}))
      all.end_literal();
    return all.out_;
  }

private:
  constexpr explicit page_reader(std::string_view html) noexcept : in_(html) {}

  constexpr bool fail(page_fault why, std::size_t from, std::size_t to) noexcept {
    out_.fault = why;
    out_.fault_at = from;
    out_.fault_size = to - from;
    return false;
  }
  constexpr bool fail_at_end() noexcept {
    return fail(page_fault::ends_inside, in_.size(), in_.size());
  }
  [[nodiscard]] constexpr bool ended() const noexcept { return at_ == in_.size(); }
  [[nodiscard]] constexpr std::string_view rest() const noexcept { return in_.substr(at_); }
  // The character `ahead` of the next, a NUL behind the end.
  [[nodiscard]] constexpr char next(std::size_t ahead = 0) const noexcept {
    return at_ + ahead < in_.size() ? in_[at_ + ahead] : '\0';
  }
  [[nodiscard]] constexpr bool at_brace() const noexcept { return next() == '{' || next() == '}'; }
  constexpr void write(char c) noexcept { out_.text[out_.size++] = c; }
  constexpr void keep(std::size_t many = 1) noexcept {
    for (; many != 0 && !ended(); --many)
      write(in_[at_++]);
  }
  constexpr void keep_spaces() noexcept {
    while (is_page_space(next()))
      keep();
  }
  constexpr void end_literal() noexcept {
    auto& part = out_.parts[out_.count];
    part.from = static_cast<std::uint16_t>(literal_);
    part.size = static_cast<std::uint16_t>(out_.size - literal_);
  }

  // At a brace: a doubled one is written once, and `doubled` is true. Else a value begins.
  constexpr bool brace(bool& doubled) noexcept {
    doubled = next(1) == next();
    if (doubled) {
      ++at_;
      keep();
      return true;
    }
    return next() == '{' || fail(page_fault::brace, at_, at_ + 1);
  }
  // At a brace where no value may stand.
  constexpr bool no_value(page_fault why) noexcept {
    bool doubled = false;
    if (!brace(doubled) || doubled)
      return doubled;
    return is_name(name_here()) ? fail(why, at_, end_of_value())
                                : fail(page_fault::name, at_, end_of_value());
  }
  // Behind the '}' of the value that begins here, and the name in it.
  [[nodiscard]] constexpr std::size_t end_of_value() const noexcept {
    const std::size_t end = in_.find('}', at_);
    return end == std::string_view::npos ? in_.size() : end + 1;
  }
  [[nodiscard]] constexpr std::string_view name_here() const noexcept {
    const std::size_t end = in_.find('}', at_);
    return end == std::string_view::npos ? std::string_view() : in_.substr(at_ + 1, end - at_ - 1);
  }
  static constexpr bool is_name(std::string_view name) noexcept {
    if (name.empty() || is_digit(name.front()))
      return false;
    for (const char c : name)
      if (!is_page_letter(c) && !is_digit(c) && c != '_' && static_cast<unsigned char>(c) < 0x80)
        return false;
    return true;
  }
  // At the '{' of a value: takes its name, and ends the literal before it.
  constexpr bool value(page_place place) noexcept {
    const std::string_view name = name_here();
    if (!is_name(name))
      return fail(page_fault::name, at_, end_of_value());
    // `&` and letters before a value would make one character of them and its first letters.
    std::size_t back = out_.size;
    while (back > literal_ && (is_page_letter(out_.text[back - 1]) ||
                               is_digit(out_.text[back - 1]) || out_.text[back - 1] == '#'))
      --back;
    if (place != page_place::boolean && back > literal_ && out_.text[back - 1] == '&')
      return fail(page_fault::half_reference, at_, end_of_value());
    end_literal();
    auto& part = out_.parts[out_.count++];
    part.name_at = static_cast<std::uint16_t>(at_ + 1);
    part.name_size = static_cast<std::uint16_t>(name.size());
    part.place = place;
    literal_ = out_.size;
    at_ = end_of_value();
    return true;
  }

  // Text and tags to the end of the piece; or, of the element `inside` (a title, a textarea),
  // text to its end tag.
  constexpr bool content(std::string_view inside) noexcept {
    while (!ended()) {
      // SVG's title may hold tags, and HTML's shows them: refused, both read it alike.
      if (next() == '<' && !inside.empty())
        return at_end_tag(inside) ? end_tag() : fail(page_fault::tag_in_text, at_, at_ + 1);
      if (!text_or_tag())
        return false;
    }
    return inside.empty() || fail_at_end();
  }
  // A character of the text, a value, or a tag with what belongs to it.
  constexpr bool text_or_tag() noexcept {
    if (next() == '<')
      return markup();
    bool doubled = true;
    if (!at_brace())
      keep();
    else if (!brace(doubled))
      return false;
    return doubled || value(page_place::text);
  }
  // Behind a <noscript>. A browser that runs scripts takes all to the first `</noscript` for
  // text, and one that does not for HTML: both have to come to its end at the same place.
  constexpr bool noscript(std::size_t from) noexcept {
    const std::size_t to = at_;
    while (!ended() && !(next() == '<' && at_end_tag("noscript")))
      ++at_;
    const std::size_t end = std::exchange(at_, to);
    while (at_ < end)
      if (!text_or_tag())
        return false;
    if (ended())
      return fail_at_end();
    return at_ == end ? end_tag() : fail(page_fault::tag, from, to);
  }
  // To the end tag of a script, or of another element whose content is no text.
  constexpr bool closed_content(std::string_view name) noexcept {
    while (!ended()) {
      if (at_brace()) {
        if (!no_value(page_fault::script))
          return false;
      } else if (next() != '<') {
        keep();
      } else if (at_end_tag(name)) {
        return end_tag();
      } else if (rest().starts_with("<!--") && is_word(name, "script")) {
        return fail(page_fault::comment_in_script, at_, at_ + 4);
      } else if (drawing_) { // where a browser reads tags in it
        return fail(page_fault::script_in_drawing, at_, at_ + 1);
      } else {
        keep();
      }
    }
    return fail_at_end();
  }
  [[nodiscard]] constexpr bool at_end_tag(std::string_view name) const noexcept {
    if (next(1) != '/')
      return false;
    for (std::size_t i = 0; i < name.size(); ++i)
      if (page_lower(next(2 + i)) != page_lower(name[i]))
        return false;
    const char behind = next(2 + name.size());
    return is_page_space(behind) || behind == '/' || behind == '>';
  }

  // At a '<' between tags.
  constexpr bool markup() noexcept {
    if (is_page_letter(next(1)))
      return tag();
    if (next(1) == '/' && is_page_letter(next(2)))
      return end_tag();
    if (rest().starts_with("<!--"))
      return comment();
    if (begins_with_word(rest(), "<!doctype"))
      return doctype();
    const std::size_t inside = next(1) == '/' ? 2 : 1;
    if (next(inside) != '{')
      return fail(page_fault::less_than, at_, at_ + 1);
    at_ += inside;
    return fail(page_fault::in_tag, at_, end_of_value());
  }
  constexpr bool comment() noexcept {
    keep(4);
    if (next() == '>' || rest().starts_with("->"))
      return fail(page_fault::comment_end, at_, at_ + 1);
    while (!ended()) {
      if (next() == '-' && rest().starts_with("-->")) {
        keep(3);
        return true;
      }
      if (next() == '-' && rest().starts_with("--!>"))
        return fail(page_fault::comment_end, at_, at_ + 4);
      if (!at_brace())
        keep();
      else if (!no_value(page_fault::comment))
        return false;
    }
    return fail_at_end();
  }
  constexpr bool doctype() noexcept {
    while (!ended() && next() != '>' && !at_brace())
      keep();
    return end_of_tag();
  }
  constexpr bool end_tag() noexcept {
    if (at_end_tag("svg") || at_end_tag("math"))
      drawing_ = false;
    keep(2);
    while (is_page_letter(next()) || is_digit(next()) || next() == '-' || next() == ':')
      keep();
    keep_spaces();
    return end_of_tag();
  }
  constexpr bool end_of_tag() noexcept {
    if (ended())
      return fail_at_end();
    if (at_brace())
      return fail(page_fault::in_tag, at_, end_of_value());
    if (next() != '>')
      return fail(page_fault::tag, at_, at_ + 1);
    keep();
    return true;
  }

  // A name in a tag, to one of `ends`.
  constexpr bool tag_name(std::string_view& name, bool of_attribute) noexcept {
    const std::size_t from = at_;
    while (!ended() && !is_page_space(next()) && next() != '/' && next() != '>') {
      if (of_attribute && next() == '=' && at_ != from)
        break;
      if (at_brace())
        return fail(page_fault::in_tag, at_, end_of_value());
      if (next() == '=' || next() == '<' || next() == '"' || next() == '\'')
        return fail(page_fault::tag, at_, at_ + 1);
      keep();
    }
    name = in_.substr(from, at_ - from);
    return true;
  }
  constexpr bool tag() noexcept {
    keep();
    const std::size_t from = at_;
    std::string_view name;
    if (!tag_name(name, false))
      return false;
    const std::size_t before = out_.count;
    bool commands = false; // it has http-equiv, whose content a browser obeys
    for (;;) {
      const std::size_t cut = out_.size;
      while (is_page_space(next()) || next() == '/')
        keep();
      if (ended())
        return fail_at_end();
      if (next() == '>')
        break;
      if (!attribute(cut, commands))
        return false;
    }
    keep();
    // An SVG animation sets an attribute of its parent, which may be an address.
    constexpr std::string_view animations[] = {"animate", "animatemotion", "animatetransform",
                                               "set"};
    if (out_.count != before && (commands || is_one_of(name, animations)))
      return fail(page_fault::commands, from, from + name.size());
    // A browser drops the line end that comes first in these: one of ours is there for it.
    constexpr std::string_view drops_a_line[] = {"listing", "pre", "textarea"};
    if (next() == '{' && next(1) != '{' && is_one_of(name, drops_a_line))
      write('\n');
    drawing_ = drawing_ || is_word(name, "svg") || is_word(name, "math");
    if (is_word(name, "title") || is_word(name, "textarea"))
      return content(name);
    if (is_word(name, "plaintext")) // which no tag ends
      return fail(page_fault::tag, from, from + name.size());
    if (is_word(name, "noscript"))
      return noscript(from - 1);
    constexpr std::string_view closed[] = {"iframe", "noembed", "noframes",
                                           "script", "style",   "xmp"};
    return !is_one_of(name, closed) || closed_content(name);
  }

  // At an attribute's name. `cut` is where the text ends without it and the space before it.
  constexpr bool attribute(std::size_t cut, bool& commands) noexcept {
    std::string_view name;
    if (!tag_name(name, true))
      return false;
    commands = commands || is_word(name, "http-equiv");
    std::size_t to_sign = 0;
    while (is_page_space(next(to_sign)))
      ++to_sign;
    if (next(to_sign) != '=')
      return true;
    keep(to_sign + 1);
    keep_spaces();
    if (next() == '"' || next() == '\'') {
      const page_attribute kind = attribute_of(name);
      return kind == page_attribute::address ? address() : quoted(name, kind, cut);
    }
    const std::size_t from = at_;
    while (!ended() && !is_page_space(next()) && next() != '>') {
      if (!at_brace())
        keep();
      else if (!no_value(page_fault::no_quotes))
        return false;
    }
    return at_ != from || fail(page_fault::tag, at_, at_ + 1);
  }
  constexpr bool quoted(std::string_view name, page_attribute kind, std::size_t cut) noexcept {
    const char quote = next();
    keep();
    const std::size_t from = at_;
    while (!ended() && next() != quote) {
      if (!at_brace()) {
        keep();
        continue;
      }
      if (kind == page_attribute::script) {
        if (!no_value(page_fault::script_attribute))
          return false;
        continue;
      }
      const std::size_t value_from = at_, value_end = end_of_value();
      bool doubled = false;
      if (!brace(doubled))
        return false;
      if (doubled)
        continue;
      if (kind == page_attribute::boolean) {
        if (value_from != from || value_end == in_.size() || in_[value_end] != quote)
          return fail(page_fault::boolean_part, value_from, value_end);
        out_.size = cut;
        if (!value(page_place::boolean))
          return false;
        write_boolean(name);
        return true;
      }
      if (!value(kind == page_attribute::truth ? page_place::truth : page_place::attribute))
        return false;
    }
    return end_of_quotes();
  }
  // What stands there when the boolean is true, with the space before it. It is no longer than
  // what the piece had in its place.
  constexpr void write_boolean(std::string_view name) noexcept {
    write(' ');
    for (const char c : name)
      write(c);
    for (const char c : {'=', '"', '"'})
      write(c);
    literal_ = out_.size;
    ++at_; // the quote
  }
  constexpr bool end_of_quotes() noexcept {
    if (ended())
      return fail_at_end();
    keep();
    return true;
  }
  constexpr bool address() noexcept {
    const char quote = next();
    keep();
    const std::size_t from = at_, before = out_.count;
    page_address link;
    while (!ended() && next() != quote) {
      if (!at_brace()) {
        if (link.ends_segment(next()) && !end_segment(link))
          return false;
        link.take(next());
        keep();
        continue;
      }
      const std::size_t value_from = at_;
      bool doubled = false;
      if (!brace(doubled))
        return false;
      if (doubled) {
        link.take('{');
        continue;
      }
      if (!link.takes_a_word())
        return is_name(name_here()) ? fail(page_fault::address, at_, end_of_value())
                                    : fail(page_fault::name, at_, end_of_value());
      if (!value(page_place::word))
        return false;
      link.word(out_.count - 1, value_from, at_);
    }
    if (!end_segment(link))
      return false;
    if (out_.count != before && link.is_odd())
      return fail(page_fault::address_text, from, at_);
    return end_of_quotes();
  }
  constexpr bool end_segment(page_address& link) noexcept {
    const page_address::ended_segment done = link.end_segment();
    if (done.is == page_address::segment::whole)
      out_.parts[done.part].place = page_place::whole_segment;
    return done.is != page_address::segment::could_be_dots ||
           fail(link.is_odd() ? page_fault::address_text : page_fault::dots, done.from, done.to);
  }

  std::string_view in_;
  std::size_t at_ = 0;      // the next character of in_
  std::size_t literal_ = 0; // where the literal that is being read begins in out_.text
  bool drawing_ = false;    // behind an <svg> or a <math> of this piece, before its end
  page_piece<N> out_{};
};

} // namespace vtr::web::detail
