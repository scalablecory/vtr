// Every attribute of the HTML standard's index (WHATWG, "Attributes", 146 names,
// but for the on... of events), and SVG 2's that may hold an address, with what a value in it
// can do. It was read name by name, so that one that is missing in page_words.hpp is found:
// web_page_pieces_test compares the two, and web_page_browser puts values into each.
#pragma once

#include <string_view>
#include <vtr/web/detail/page_words.hpp>

namespace web_test {

struct attribute_group {
  vtr::web::detail::page_attribute is;
  std::string_view names; // with a space between two
};
inline constexpr attribute_group attribute_groups[] = {
    // A text, a number, an ID, or a word that changes how something looks or is typed.
    {vtr::web::detail::page_attribute::words,
     "abbr accept accesskey alt autocapitalize autocomplete autocorrect blocking class closedby "
     "color colorspace cols colspan commandfor content contenteditable coords datetime decoding "
     "dir dirname download draggable enterkeyhint fetchpriority for form headers headingoffset "
     "height high hreflang id imagesizes inputmode itemprop itemref kind label lang list loading "
     "low max maxlength media min minlength name optimum pattern placeholder popover "
     "popovertarget popovertargetaction preload rows rowspan scope shape size sizes slot span "
     "spellcheck srclang start step tabindex title translate value width wrap "
     "writingsuggestions"},
    {vtr::web::detail::page_attribute::boolean,
     "allowfullscreen alpha async autofocus autoplay checked controls customelementregistry "
     "default defer disabled formnovalidate headingreset hidden inert ismap itemscope loop "
     "multiple muted nomodule novalidate open playsinline readonly required reversed selected "
     "shadowrootclonable shadowrootcustomelementregistry shadowrootdelegatesfocus "
     "shadowrootserializable switch"},
    {vtr::web::detail::page_attribute::address,
     "action cite data formaction href itemid itemtype ping poster src usemap xlink:href"},
    // What a frame, a script or a form may do, where it opens, what is told to others.
    {vtr::web::detail::page_attribute::order,
     "accept-charset allow as charset command crossorigin enctype formenctype formmethod "
     "formtarget http-equiv integrity is method nonce referrerpolicy rel sandbox shadowrootmode "
     "shadowrootslotassignment target type attributionsrc"},
    {vtr::web::detail::page_attribute::script, "imagesrcset srcdoc srcset style onclick onx"},
    {vtr::web::detail::page_attribute::paint, "fill stroke stop-color flood-color lighting-color"},
    {vtr::web::detail::page_attribute::drawing,
     "mask clip-path filter cursor marker marker-start marker-mid marker-end"},
};

// Calls use(kind, name) for each.
constexpr void each_attribute(auto use) {
  for (const attribute_group& group : attribute_groups)
    for (std::string_view left = group.names; !left.empty();) {
      const std::size_t end = left.find(' ');
      use(group.is, left.substr(0, end));
      left = end == std::string_view::npos ? std::string_view() : left.substr(end + 1);
    }
}

} // namespace web_test
