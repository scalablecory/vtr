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
#include <vtr/web/detail/page_words.hpp>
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
  mailbox,       // behind mailto:
  mailbox_part,  // the same, of a mailbox whose '@' is the program's
  phone,         // behind tel:
  paint,         // in an attribute of a drawing: a color, or a name in url(#...)
};

constexpr bool is_page_space(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}
constexpr bool is_page_letter(char c) noexcept {
  return page_lower(c) >= 'a' && page_lower(c) <= 'z';
}

// What a piece is written as: `text`, cut at each value. The literal before value i is
// parts[i]'s, and what is left behind the last value is parts[count]'s. A boolean's
// `checked=""` stands between its part's literal and the next one's.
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
    if (N > 0x2000 + 1) // dense tags of twice the size are too many steps for Clang
      (void)all.fail(page_fault::too_long, 0, 0);
    else if (all.content({}) && all.ends_whole())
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
  // Up to the next `stop`, brace, or the end. Without a call for each character: Clang gives a
  // constant a million steps, which have to do for a page with its style sheet in it.
  constexpr void keep_to(char stop) noexcept {
    const char* const from = in_.data();
    const std::size_t end = in_.size();
    std::size_t at = at_, to = out_.size;
    while (at != end && from[at] != stop && from[at] != '{' && from[at] != '}')
      out_.text[to++] = from[at++];
    at_ = at;
    out_.size = to;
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
  // Where a `&` and what could be a character's name begin that the literal ends with, npos when
  // it does not: what follows, here or in the next piece, would become a part of the name.
  [[nodiscard]] constexpr std::size_t open_reference() const noexcept {
    std::size_t back = out_.size;
    while (back > literal_ && (is_page_letter(out_.text[back - 1]) ||
                               is_digit(out_.text[back - 1]) || out_.text[back - 1] == '#'))
      --back;
    return back > literal_ && out_.text[back - 1] == '&' ? back - 1 : std::string_view::npos;
  }
  constexpr bool ends_whole() noexcept {
    const std::size_t open = open_reference();
    return open == std::string_view::npos ||
           fail(page_fault::open_reference, in_.size() - (out_.size - open), in_.size());
  }
  // At the '{' of a value: takes its name, and ends the literal before it.
  constexpr bool value(page_place place) noexcept {
    const std::string_view name = name_here();
    if (!is_name(name))
      return fail(page_fault::name, at_, end_of_value());
    if (place != page_place::boolean && open_reference() != std::string_view::npos)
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
    for (keep_to('<'); !ended(); keep_to('<')) {
      // SVG's title may hold tags, and HTML's shows them: refused, both read it alike.
      if (next() == '<' && !inside.empty())
        return at_end_tag(inside) ? end_tag() : fail(page_fault::tag_in_text, at_, at_ + 1);
      if (!text_or_tag())
        return false;
    }
    return inside.empty() || fail_at_end();
  }
  // At a '<' or a brace: a tag with what belongs to it, or a value.
  constexpr bool text_or_tag() noexcept {
    if (next() == '<')
      return markup();
    bool doubled = false;
    return brace(doubled) && (doubled || value(page_place::text));
  }
  // Behind a <noscript>. A browser that runs scripts takes all to the first `</noscript` for
  // text, and one that does not for HTML: both have to come to its end at the same place.
  constexpr bool noscript(std::size_t from) noexcept {
    const std::size_t to = at_;
    while (!ended() && !(next() == '<' && at_end_tag("noscript")))
      ++at_;
    const std::size_t end = std::exchange(at_, to);
    for (keep_to('<'); at_ < end; keep_to('<'))
      if (!text_or_tag())
        return false;
    if (ended())
      return fail_at_end();
    return at_ == end ? end_tag() : fail(page_fault::tag, from, to);
  }
  // To the end tag of a script, or of another element whose content is no text. In a drawing a
  // browser reads the content as tags: nothing in it may begin one, for both to end here.
  constexpr bool closed_content(std::string_view name) noexcept {
    for (keep_to('<'); !ended(); keep_to('<')) {
      if (at_brace()) {
        if (!no_value(page_fault::script))
          return false;
      } else if (at_end_tag(name)) {
        return end_tag();
      } else if (is_page_letter(next(1)) || next(1) == '/' || next(1) == '!' || next(1) == '?') {
        return fail(page_fault::tag_in_script, at_, at_ + 2);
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
    for (keep_to('-'); !ended(); keep_to('-')) {
      if (rest().starts_with("-->")) {
        keep(3);
        return true;
      }
      if (rest().starts_with("--!>"))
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
    keep(2);
    std::string_view name;
    if (!tag_name(name, false))
      return false;
    if (next() == '>') {
      keep();
      return true;
    }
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
    const std::size_t from = at_, end = in_.size();
    const char* const text = in_.data();
    std::size_t at = at_, to = out_.size;
    while (at != end && static_cast<unsigned char>(text[at]) > ' ' && text[at] != '/' &&
           text[at] != '>' && text[at] != '=' && text[at] != '<' && text[at] != '"' &&
           text[at] != '\'' && text[at] != '{' && text[at] != '}')
      out_.text[to++] = text[at++];
    at_ = at;
    out_.size = to;
    name = in_.substr(from, at - from);
    const char c = next();
    if (at == end || is_page_space(c) || c == '/' || c == '>' ||
        (of_attribute && c == '=' && at != from))
      return true;
    return at_brace() ? fail(page_fault::in_tag, at, end_of_value())
                      : fail(page_fault::tag, at, at + 1);
  }
  constexpr bool tag() noexcept {
    keep();
    const std::size_t from = at_;
    std::string_view name;
    if (!tag_name(name, false))
      return false;
    const page_tag is = page_tags.find(name, page_tag::any);
    const std::size_t before = out_.count;
    told said;
    while (next() != '>') {
      while (is_page_space(next()) || next() == '/')
        keep();
      if (ended())
        return fail_at_end();
      if (next() == '>')
        break;
      if (!attribute(is, said))
        return false;
    }
    keep();
    if (out_.count != before && (said.http_equiv || is == page_tag::animation))
      return fail(page_fault::commands, from, from + name.size());
    if (out_.count != before && said.named && !is_told_to_others(said.name))
      return fail(page_fault::meta, from - 1, at_);
    return behind_tag(is, name, from);
  }
  // Behind the '>' of a tag, whose name is at `from`.
  constexpr bool behind_tag(page_tag is, std::string_view name, std::size_t from) noexcept {
    if ((is == page_tag::drops_line || is == page_tag::text_after_line) && next() == '{' &&
        next(1) != '{')
      write('\n'); // for the browser to drop, and not the value's own
    switch (is) {
    case page_tag::text_only:
    case page_tag::text_after_line:
      return content(name);
    case page_tag::endless:
      return fail(page_fault::tag, from, from + name.size());
    case page_tag::noscript:
      return noscript(from - 1);
    case page_tag::closed:
      return closed_content(name);
    default:
      return true;
    }
  }

  // What a tag has said that changes what its other attributes mean.
  struct told {
    bool http_equiv = false; // whose `content` a browser obeys
    bool named = false;      // a <meta>, by `name`: the first one counts
    std::string_view name;
  };

  // At an attribute's name.
  constexpr bool attribute(page_tag tag, told& said) noexcept {
    const std::size_t cut = out_.size;
    std::string_view name;
    if (!tag_name(name, true))
      return false;
    const page_attribute kind = attribute_of(name);
    said.http_equiv =
        said.http_equiv || (kind == page_attribute::order && is_word(name, "http-equiv"));
    const bool names = tag == page_tag::meta && !said.named && is_word(name, "name");
    said.named = said.named || names;
    std::size_t to_sign = 0;
    while (is_page_space(next(to_sign)))
      ++to_sign;
    if (next(to_sign) != '=')
      return true;
    keep(to_sign + 1);
    keep_spaces();
    const std::size_t from = at_;
    if (next() == '"' || next() == '\'') {
      if (!(kind == page_attribute::address ? address() : quoted(name, kind, cut)))
        return false;
      if (names)
        said.name = in_.substr(from + 1, at_ - from - 2);
      return behind_quotes();
    }
    while (!ended() && !is_page_space(next()) && next() != '>') {
      if (!at_brace())
        keep();
      else if (!no_value(page_fault::no_quotes))
        return false;
    }
    if (names)
      said.name = in_.substr(from, at_ - from);
    return at_ != from || fail(page_fault::tag, at_, at_ + 1);
  }
  // Behind the quote that ended a value. What stands there without a space is an attribute to a
  // browser: the rest of a text with an apostrophe in it, or one that would grow together with
  // what is before a boolean that is not there.
  constexpr bool behind_quotes() noexcept {
    if (ended() || is_page_space(next()) || next() == '/' || next() == '>')
      return true;
    std::size_t size = 1;
    while (is_page_letter(next(size)) || next(size) == '-')
      ++size;
    return fail(page_fault::no_space, at_, at_ + size);
  }
  constexpr bool quoted(std::string_view name, page_attribute kind, std::size_t cut) noexcept {
    const char quote = next();
    keep();
    const std::size_t from = at_;
    for (keep_to(quote); !ended() && next() != quote; keep_to(quote)) {
      if (kind == page_attribute::script || kind == page_attribute::order ||
          kind == page_attribute::unknown) {
        if (!no_value(kind == page_attribute::script  ? page_fault::script_attribute
                      : kind == page_attribute::order ? page_fault::order
                                                      : page_fault::unknown_attribute))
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
      const bool drawn = kind == page_attribute::paint || kind == page_attribute::drawing;
      if (drawn && !takes_paint(in_.substr(from, value_from - from), kind))
        return no_value(page_fault::drawing);
      if (!value(kind == page_attribute::truth ? page_place::truth
                 : drawn                       ? page_place::paint
                                               : page_place::attribute))
        return false;
    }
    return end_of_quotes();
  }
  // Whether a value may follow `before` in an attribute of a drawing: as a color, whose own
  // brackets are looked at when it is written, or behind `url(#`, which stays on the page.
  static constexpr bool takes_paint(std::string_view before, page_attribute kind) noexcept {
    if (before.find_first_of("&\\") != std::string_view::npos)
      return false; // which could be brackets
    const std::size_t open = before.rfind('(');
    if (open == std::string_view::npos || before.find(')', open) != std::string_view::npos)
      return kind == page_attribute::paint;
    if (is_color_function(before.substr(0, open)))
      return true;
    std::size_t at = open + 1;
    while (at < before.size() && (before[at] == ' ' || before[at] == '\'' || before[at] == '"'))
      ++at;
    return at < before.size() && before[at] == '#';
  }
  // What stands there when the boolean is true; the space before it is there without it too. It
  // is no longer than what the piece had in its place.
  constexpr void write_boolean(std::string_view name) noexcept {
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
    std::size_t mailbox = before; // its first value
    bool has_site = false;        // the mailbox, by a '@' of the program's
    while (!ended() && next() != quote) {
      if (!at_brace()) {
        has_site = has_site || (link.is_mailbox() && next() == '@');
        if (next() == ',' || next() == '?') {
          end_mailbox(mailbox, has_site);
          mailbox = out_.count;
          has_site = false;
        }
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
      if (!value(link.is_mailbox() ? page_place::mailbox
                 : link.is_phone() ? page_place::phone
                                   : page_place::word))
        return false;
      link.word(out_.count - 1, value_from, at_);
    }
    end_mailbox(mailbox, has_site);
    if (!end_segment(link))
      return false;
    if (out_.count != before && link.is_odd())
      return fail(page_fault::address_text, from, at_);
    return end_of_quotes();
  }
  // The values from `first` on are of one mailbox.
  constexpr void end_mailbox(std::size_t first, bool has_site) noexcept {
    for (; has_site && first != out_.count; ++first)
      out_.parts[first].place = page_place::mailbox_part;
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
  page_piece<N> out_{};
};

} // namespace vtr::web::detail
