// What can be wrong with a piece of HTML (page_piece.hpp), and the sentence that the compiler
// says about it: what is wrong, and what to write instead. Used while compiling alone.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vtr::web::detail {

// Why a piece does not compile.
enum class page_fault : std::uint8_t {
  none,
  too_long,
  // The braces:
  brace,
  name,
  half_reference,
  // The HTML:
  open_reference,
  less_than,
  tag,
  no_space,
  comment_end,
  tag_in_script,
  tag_in_text,
  ends_inside,
  // Where a value stands:
  in_tag,
  no_quotes,
  comment,
  script,
  script_attribute,
  unknown_attribute,
  order,
  meta,
  drawing,
  address,
  address_text,
  dots,
  boolean_part,
  commands,
  // The value itself, which page.hpp finds:
  unknown_name,
  no_values,
  no_names,
  bool_here,
  no_bool,
  fraction,
  type,
};

// In each sentence a '@' stands for what the program wrote there, and a '~' for the same without
// its braces.
constexpr std::string_view explain(page_fault why) noexcept {
  switch (why) {
  case page_fault::none:
    break;
  case page_fault::too_long:
    return "a piece has 8 KB at most: split it into two pieces";
  case page_fault::brace:
    return "a brace that belongs to the text is written twice: {{ and }}";
  case page_fault::name:
    return "`@` is no name of a member. A brace that belongs to the text (a style's, a "
           "script's) is written twice: {{ and }}";
  case page_fault::half_reference:
    return "the & before `@` would begin a character's name; write &amp;";
  case page_fault::open_reference:
    return "the piece ends with `@`, which would begin a character's name with what the next "
           "piece writes: write &amp;, or the ; behind the name";
  case page_fault::less_than:
    return "a < that begins no tag is written &lt;";
  case page_fault::tag:
    return "a browser would not read this tag as it stands, from `@` on: is a quote or a > "
           "missing?";
  case page_fault::no_space:
    return "`@` stands right behind the quote that ends a value: a space is missing there, or "
           "the quote at an earlier value's end. A quote that belongs to the value is written "
           "&#39; or &quot;";
  case page_fault::comment_end:
    return "a comment begins with <!-- and a space, and ends with -->";
  case page_fault::tag_in_script:
    return "`@` in a script or a style begins a tag for a browser that reads it as a part of a "
           "drawing (<svg>), and it would end elsewhere. Write a space behind the <, as in "
           "i < n, or put the script into a file of its own";
  case page_fault::tag_in_text:
    return "a title or a textarea holds text alone; a < in it is written &lt;";
  case page_fault::ends_inside:
    return "a piece ends between tags; this one ends inside a tag, a comment, a script, a "
           "style, a title or a textarea";
  case page_fault::in_tag:
    return "`@` stands in a tag, where only an attribute's value in quotes can be put in: "
           "class=\"{name}\", or checked=\"{yes}\" with a bool";
  case page_fault::no_quotes:
    return "`@` needs quotes around it: a value without them ends at its first space";
  case page_fault::comment:
    return "`@` stands in a comment, where no value is put: leave it out, or write {{~}} when "
           "the braces are the comment's own";
  case page_fault::script:
    return "`@` stands in a script, a style or a frame. When the braces belong to it, write "
           "them twice: {{~}}. A value of yours is not safe there: give it to a tag as "
           "data-value=\"@\", which a script reads";
  case page_fault::script_attribute:
    return "`@` stands in an attribute that is a script or a style (on..., style, srcset, "
           "srcdoc), where no text is safe. Give it to data-value=\"@\", or choose a class. "
           "Braces of the script's own are written twice: {{~}}";
  case page_fault::unknown_attribute:
    return "`@` stands in an attribute that is not the standard's, and a script may run what is "
           "in it: write data-..., or the word itself";
  case page_fault::order:
    return "`@` stands in an attribute whose words a browser obeys (rel, target, type, method, "
           "sandbox and their like): write the word itself, in one piece for each case";
  case page_fault::meta:
    return "a value stands in `@`, which a browser may obey. Beside a value the name is "
           "description, author, keywords, theme-color, og:... or twitter:...; for any other "
           "write the content itself";
  case page_fault::drawing:
    return "`@` could be the address of another site's drawing. In fill, stroke and the colors "
           "of a drawing it is a color; there, and in mask, filter, clip-path, cursor and "
           "marker, it may be a name on this page: url(#@)";
  case page_fault::address:
    return "`@` could choose the site, or be a script. What is put into an address stands "
           "behind a / of its path, its ? or its #, as in href=\"/items/@\", or behind mailto: "
           "or tel:";
  case page_fault::address_text:
    return "an address with a value in it has no space, no \\, no unfinished %.. and no & "
           "before its ?, for which a browser reads something else (nor /, # or % behind "
           "mailto: and tel:): `@`";
  case page_fault::dots:
    return "`@` stands with other values or dots alone between two / of an address, and could "
           "be the .. that leads elsewhere. One value for each, or a letter beside it";
  case page_fault::boolean_part:
    return "`@` has to be the whole value of this attribute, which is there or is not";
  case page_fault::commands:
    return "nothing is put into `@`: a browser takes orders from it (http-equiv, or an "
           "animation that sets an address)";
  case page_fault::unknown_name:
    return "the struct has no member `@`. It has: ";
  case page_fault::no_values:
    return "`@` needs a struct with a member of this name: out.add<\"...\">(it)";
  case page_fault::no_names:
    return "a struct is given, and no {name} of it is in the piece";
  case page_fault::bool_here:
    return "the bool `@` stands where a word is shown: choose the word in the program. A bool "
           "is for attributes that are there or not (checked, disabled, hidden), and for "
           "aria-... and data-..., where it is true or false";
  case page_fault::no_bool:
    return "this attribute is there or is not, whatever its value says: `@` has to be a bool";
  case page_fault::fraction:
    return "how many places of `@` are shown is the program's choice: give what "
           "charconv::fixed(value, 2) returns, in a member of the type "
           "charconv::text<charconv::max_fixed_text>";
  case page_fault::type:
    return "a page shows text and whole numbers, and `@` is neither: make a text of it first";
  }
  return "";
}

// A sentence with room for one of the above, the names of a struct and a part of the piece.
struct page_message {
  char text[900]{};
  std::size_t length = 0;

  constexpr void add(std::string_view more) noexcept {
    for (const char c : more)
      if (length < sizeof text)
        text[length++] = c;
  }
  [[nodiscard]] constexpr const char* data() const noexcept { return text; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return length; }
};

// The sentence for `why`, about html[at, at + size), with what stands around it.
constexpr page_message message_of(page_fault why, std::string_view html, std::size_t at,
                                  std::size_t size, std::string_view names = {}) noexcept {
  page_message out;
  out.add("web::page: ");
  const std::string_view here = html.substr(at, size < 60 ? size : 60);
  for (const char c : explain(why)) {
    if (c == '@')
      out.add(here);
    else if (c == '~')
      out.add(here.size() > 2 ? here.substr(1, here.size() - 2) : here);
    else
      out.add({&c, 1});
  }
  out.add(names);
  constexpr std::size_t before = 40, behind = 20;
  const std::size_t from = at > before ? at - before : 0;
  out.add(". In: ");
  out.add(from == 0 ? "" : "...");
  out.add(html.substr(from, at + size + behind - from));
  out.add(at + size + behind < html.size() ? "..." : "");
  return out;
}

} // namespace vtr::web::detail
