// The names in HTML that mean something to a browser, for the reader of a page's pieces
// (page_piece.hpp): tags whose content is read otherwise, and attributes whose value is more
// than a text. Sources: the index of the HTML standard (WHATWG, "Attributes"), read whole;
// SVG 2 and its presentation attributes; what older pages have. tests/web_page_attributes.hpp
// holds the standard's whole list, with the kind of each.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vtr::web::detail {

constexpr char page_lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}
// Whether `text` begins with `word`, which is in small letters, in letters of either size.
constexpr bool begins_with_word(std::string_view text, std::string_view word) noexcept {
  if (text.size() < word.size())
    return false;
  for (std::size_t i = 0; i < word.size(); ++i)
    if (text[i] != word[i] && page_lower(text[i]) != word[i])
      return false;
  return true;
}
constexpr bool is_word(std::string_view text, std::string_view word) noexcept {
  return text.size() == word.size() && begins_with_word(text, word);
}

// Words in small letters with what each means, by their length: a page asks for each of its
// tags and attributes, and Clang gives a constant a million steps for all of them.
template <class Meaning, std::size_t N>
class page_dictionary {
public:
  struct entry {
    std::string_view word;
    Meaning is;
  };
  // `plain` are more words, all of one meaning, with a space between two.
  consteval explicit page_dictionary(const entry (&some)[N], std::string_view plain = {},
                                     Meaning of_plain = {}) noexcept {
    entry all[room]{};
    std::size_t filled = 0, count = 0;
    for (const entry& each : some)
      all[count++] = each;
    while (!plain.empty()) {
      const std::size_t end = plain.find(' ');
      all[count++] = {plain.substr(0, end), of_plain};
      plain.remove_prefix(end == std::string_view::npos ? plain.size() : end + 1);
    }
    for (std::size_t size = 0; size <= longest; ++size) {
      from_[size] = static_cast<std::uint8_t>(filled);
      for (const entry& each : all)
        if (size != 0 && each.word.size() == size)
          sorted_[filled++] = each;
    }
    from_[longest + 1] = static_cast<std::uint8_t>(filled);
    if (filled != count)
      a_word_is_too_long();
  }
  [[nodiscard]] constexpr Meaning find(std::string_view word, Meaning otherwise) const noexcept {
    if (word.size() > longest)
      return otherwise;
    for (std::size_t i = from_[word.size()]; i != from_[word.size() + 1]; ++i)
      if (begins_with_word(word, sorted_[i].word))
        return sorted_[i].is;
    return otherwise;
  }

private:
  static constexpr std::size_t longest = 31, room = 255;
  static void a_word_is_too_long() noexcept; // no constant expression

  entry sorted_[room]{};
  std::uint8_t from_[longest + 2]{}; // where the words of a length begin
};

// What a tag's name says about what stands behind it.
enum class page_tag : std::uint8_t {
  any,
  text_only,       // a title: no tag is read in it
  text_after_line, // a textarea, of which a browser drops a line end that comes first
  drops_line,      // the same with tags in it
  closed,          // a script and its like: no text, and it ends at its own end tag
  noscript,        // text or tags, as the browser runs scripts or not
  endless,         // no tag ends it
  animation,       // of SVG: sets an attribute of its parent, which may be an address
  meta,
};
inline constexpr page_dictionary<page_tag, 17> page_tags({{"title", page_tag::text_only},
                                                          {"textarea", page_tag::text_after_line},
                                                          {"pre", page_tag::drops_line},
                                                          {"listing", page_tag::drops_line},
                                                          {"iframe", page_tag::closed},
                                                          {"noembed", page_tag::closed},
                                                          {"noframes", page_tag::closed},
                                                          {"style", page_tag::closed},
                                                          {"xmp", page_tag::closed},
                                                          {"script", page_tag::closed},
                                                          {"noscript", page_tag::noscript},
                                                          {"plaintext", page_tag::endless},
                                                          {"animate", page_tag::animation},
                                                          {"animatemotion", page_tag::animation},
                                                          {"animatetransform", page_tag::animation},
                                                          {"set", page_tag::animation},
                                                          {"meta", page_tag::meta}});

// What an attribute's value is to a browser.
enum class page_attribute : std::uint8_t {
  unknown, // in no list here: a library's scripts may run it, or an old browser obey it
  words,   // a text, a number or an ID, which does nothing by itself
  truth,   // the same, in which a bool is a word too
  boolean, // the attribute is there or is not
  address,
  paint,   // a color, or url(...) of a drawing that may lie anywhere
  drawing, // the same without a color
  order,   // one of a few words, which the browser obeys: what may run, who may see what
  script,  // or a style, several addresses, a page of its own: no text is safe in it
};
inline constexpr page_dictionary<page_attribute, 105> page_attributes(
    {// The index says "Boolean attribute"; `hidden` is as good as one. Then older pages'.
     {"allowfullscreen", page_attribute::boolean},
     {"alpha", page_attribute::boolean},
     {"async", page_attribute::boolean},
     {"autofocus", page_attribute::boolean},
     {"autoplay", page_attribute::boolean},
     {"checked", page_attribute::boolean},
     {"controls", page_attribute::boolean},
     {"customelementregistry", page_attribute::boolean},
     {"default", page_attribute::boolean},
     {"defer", page_attribute::boolean},
     {"disabled", page_attribute::boolean},
     {"formnovalidate", page_attribute::boolean},
     {"headingreset", page_attribute::boolean},
     {"hidden", page_attribute::boolean},
     {"inert", page_attribute::boolean},
     {"ismap", page_attribute::boolean},
     {"itemscope", page_attribute::boolean},
     {"loop", page_attribute::boolean},
     {"multiple", page_attribute::boolean},
     {"muted", page_attribute::boolean},
     {"nomodule", page_attribute::boolean},
     {"novalidate", page_attribute::boolean},
     {"open", page_attribute::boolean},
     {"playsinline", page_attribute::boolean},
     {"readonly", page_attribute::boolean},
     {"required", page_attribute::boolean},
     {"reversed", page_attribute::boolean},
     {"selected", page_attribute::boolean},
     {"shadowrootclonable", page_attribute::boolean},
     {"shadowrootcustomelementregistry", page_attribute::boolean},
     {"shadowrootdelegatesfocus", page_attribute::boolean},
     {"shadowrootserializable", page_attribute::boolean},
     {"switch", page_attribute::boolean},
     {"compact", page_attribute::boolean},
     {"noshade", page_attribute::boolean},
     {"nowrap", page_attribute::boolean},
     // The index says URL, or older pages and SVG have one there.
     {"action", page_attribute::address},
     {"archive", page_attribute::address},
     {"background", page_attribute::address},
     {"cite", page_attribute::address},
     {"classid", page_attribute::address},
     {"code", page_attribute::address},
     {"codebase", page_attribute::address},
     {"data", page_attribute::address},
     {"dynsrc", page_attribute::address},
     {"formaction", page_attribute::address},
     {"href", page_attribute::address},
     {"icon", page_attribute::address},
     {"itemid", page_attribute::address},
     {"itemtype", page_attribute::address},
     {"longdesc", page_attribute::address},
     {"lowsrc", page_attribute::address},
     {"manifest", page_attribute::address},
     {"object", page_attribute::address},
     {"ping", page_attribute::address},
     {"poster", page_attribute::address},
     {"profile", page_attribute::address},
     {"src", page_attribute::address},
     {"usemap", page_attribute::address},
     {"xlink:href", page_attribute::address},
     {"xml:base", page_attribute::address},
     // SVG's presentation attributes with <paint> or <color>, and those with a url(...) alone.
     {"fill", page_attribute::paint},
     {"flood-color", page_attribute::paint},
     {"lighting-color", page_attribute::paint},
     {"stop-color", page_attribute::paint},
     {"stroke", page_attribute::paint},
     {"clip-path", page_attribute::drawing},
     {"cursor", page_attribute::drawing},
     {"filter", page_attribute::drawing},
     {"marker", page_attribute::drawing},
     {"marker-end", page_attribute::drawing},
     {"marker-mid", page_attribute::drawing},
     {"marker-start", page_attribute::drawing},
     {"mask", page_attribute::drawing},
     // What a frame, a script or a form may do, where it opens, and what is said to others.
     {"accept-charset", page_attribute::order},
     {"allow", page_attribute::order},
     {"as", page_attribute::order},
     {"attributionsrc", page_attribute::order},
     {"charset", page_attribute::order},
     {"command", page_attribute::order},
     {"credentialless", page_attribute::order},
     {"crossorigin", page_attribute::order},
     {"csp", page_attribute::order},
     {"enctype", page_attribute::order},
     {"formenctype", page_attribute::order},
     {"formmethod", page_attribute::order},
     {"formtarget", page_attribute::order},
     {"http-equiv", page_attribute::order},
     {"integrity", page_attribute::order},
     {"is", page_attribute::order},
     {"language", page_attribute::order},
     {"method", page_attribute::order},
     {"nonce", page_attribute::order},
     {"referrerpolicy", page_attribute::order},
     {"rel", page_attribute::order},
     {"rev", page_attribute::order},
     {"sandbox", page_attribute::order},
     {"shadowrootmode", page_attribute::order},
     {"shadowrootslotassignment", page_attribute::order},
     {"target", page_attribute::order},
     {"type", page_attribute::order},
     // And on...
     {"imagesrcset", page_attribute::script},
     {"srcdoc", page_attribute::script},
     {"srcset", page_attribute::script},
     {"style", page_attribute::script}},
    // The rest of the index, `role` and `property`; then what a drawing says in numbers and words.
    "abbr accept accesskey alt autocapitalize autocomplete autocorrect blocking class closedby "
    "color colorspace cols colspan commandfor content contenteditable coords datetime decoding "
    "dir dirname download draggable enterkeyhint fetchpriority for form headers headingoffset "
    "height high hreflang id imagesizes inputmode itemprop itemref kind label lang list loading "
    "low max maxlength media min minlength name optimum pattern placeholder popover "
    "popovertarget popovertargetaction preload property role rows rowspan scope shape size sizes "
    "slot span spellcheck srclang start step tabindex title translate value width wrap "
    "writingsuggestions "
    "cx cy d dominant-baseline dx dy fill-opacity fill-rule font-family font-size font-style "
    "font-weight fr fx fy gradienttransform gradientunits letter-spacing markerheight markerwidth "
    "offset opacity orient pathlength patterntransform patternunits points preserveaspectratio r "
    "refx refy rotate rx ry startoffset stop-opacity stroke-dasharray stroke-dashoffset "
    "stroke-linecap stroke-linejoin stroke-opacity stroke-width text-anchor textlength transform "
    "viewbox visibility x x1 x2 y y1 y2",
    page_attribute::words);

constexpr page_attribute attribute_of(std::string_view name) noexcept {
  if (name.size() > 2 && page_lower(name[0]) == 'o' && page_lower(name[1]) == 'n')
    return page_attribute::script;
  // htmx runs what stands in its attributes, whose names it takes with data- too.
  if (name.size() > 5 && !begins_with_word(name, "data-hx-") &&
      (begins_with_word(name, "aria-") || begins_with_word(name, "data-")))
    return page_attribute::truth;
  return page_attributes.find(name, page_attribute::unknown);
}

// Whether what a <meta> of this name says is shown or read by others, and obeyed by no browser.
constexpr bool is_told_to_others(std::string_view name) noexcept {
  for (const std::string_view word : {"application-name", "apple-mobile-web-app-title", "author",
                                      "description", "keywords", "theme-color"})
    if (is_word(name, word))
      return true;
  for (const std::string_view group :
       {"article:", "citation_", "dc.", "fb:", "og:", "product:", "twitter:"})
    if (begins_with_word(name, group))
      return true;
  return false;
}

// Whether a `(` behind `before` belongs to a color, not to a url(...) or its like.
constexpr bool is_color_function(std::string_view before) noexcept {
  std::size_t from = before.size();
  while (from != 0 && before[from - 1] != ' ' && before[from - 1] != ',' &&
         before[from - 1] != '(' && before[from - 1] != ')')
    --from;
  for (const std::string_view color :
       {"rgb", "rgba", "hsl", "hsla", "hwb", "lab", "lch", "oklab", "oklch", "color"})
    if (is_word(before.substr(from), color))
      return true;
  return false;
}

} // namespace vtr::web::detail
