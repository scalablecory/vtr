// What stands in a script, a style, or another element whose content is no text to a browser,
// read as if it were HTML. Between tags a browser takes it for text up to the end tag; in a
// drawing (<svg>, <math>), or where it ignores the tag (in a <select>), it reads tags there. A
// piece cannot know which: a drawing may have begun in an earlier one. So both have to come to
// the end tag in a state from which they go on alike.
#pragma once

#include <cstddef>
#include <string_view>

namespace vtr::web::detail {

// Behind the '>' of the tag whose '<' is at `at`, as the HTML standard's tokenizer finds it
// (WHATWG, 13.2.5.6 to 13.2.5.40): a '>' in quotes does not end it, and quotes begin behind a
// '=' alone. `end` when the tag is still open there, and npos when it is in quotes.
constexpr std::size_t behind_open_tag(std::string_view html, std::size_t at,
                                      std::size_t end) noexcept {
  enum { of_tag, before_name, name, behind_name, before_value, value } state = of_tag;
  for (++at; at < end; ++at) {
    const char c = html[at];
    if (c == '>')
      return at + 1;
    const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
    if (state == before_value) {
      if (c == '"' || c == '\'') {
        at = html.find(c, at + 1);
        if (at >= end)
          return std::string_view::npos;
        state = before_name;
      } else if (!space) {
        state = value;
      }
    } else if (state == value) {
      state = space ? before_name : value;
    } else if (c == '/') {
      state = before_name;
    } else if (c == '=' && (state == name || state == behind_name)) {
      state = before_value;
    } else if (space) {
      state = state == name || state == behind_name ? behind_name : before_name;
    } else if (state != of_tag) {
      state = name;
    }
  }
  return end;
}

// The '<' in [from, end) behind which something is still open at `end`, when tags are read
// there: a quote in a tag, a comment, a CDATA section. `end` when there is none.
constexpr std::size_t open_at_end(std::string_view html, std::size_t from,
                                  std::size_t end) noexcept {
  const auto is_letter = [&](std::size_t at) {
    return at < end &&
           ((html[at] >= 'a' && html[at] <= 'z') || (html[at] >= 'A' && html[at] <= 'Z'));
  };
  for (std::size_t at = from; (at = html.find('<', at)) < end;) {
    const std::string_view rest = html.substr(at);
    std::size_t behind = at + 1;
    if (rest.starts_with("<!--")) {
      // The dashes of `<!-->` begin the comment and end it.
      const std::size_t usual = html.find("-->", at + 2), odd = html.find("--!>", at + 4);
      behind = usual < odd ? usual + 3 : odd == std::string_view::npos ? odd : odd + 4;
    } else if (rest.starts_with("<![CDATA[")) {
      // Outside of a drawing it is a comment that the next '>' ends.
      const std::size_t next = html.find('>', at), last = html.find("]]>", at);
      if (next < end && open_at_end(html, next + 1, end) != end)
        return at;
      behind = last == std::string_view::npos ? last : last + 3;
    } else if (is_letter(at + 1) || (at + 1 < end && html[at + 1] == '/' && is_letter(at + 2))) {
      behind = behind_open_tag(html, at, end);
    } else if (at + 1 < end &&
               (html[at + 1] == '!' || html[at + 1] == '?' || html[at + 1] == '/')) {
      behind = html.find('>', at); // of a comment of another kind, which the end tag's ends too
      behind = behind < end ? behind + 1 : end;
    }
    if (behind > end)
      return at;
    at = behind;
  }
  return end;
}

} // namespace vtr::web::detail
