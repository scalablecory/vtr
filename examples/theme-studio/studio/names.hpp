// The roles that the studio shows, by the words that a person has for them.
#pragma once

#include <string_view>

#include <vtr/theme/role.hpp>

namespace studio {

struct named_role {
  vtr::theme::role who;
  std::string_view words;  // on its own: "Main button"
  std::string_view inside; // in a sentence: "the main button"
};

namespace detail {
using namespace vtr::theme::roles;
}

inline constexpr named_role named_roles[] = {
    {detail::ground, "Page", "the page"},
    {detail::surface, "Card", "a card"},
    {detail::raised, "Field or menu", "a field or menu"},
    {detail::text, "Text", "text"},
    {detail::text_soft, "Quiet text", "quiet text"},
    {detail::text_faint, "Faint text", "faint text"},
    {detail::disabled, "Switched off", "what is switched off"},
    {detail::border, "Divider", "a divider"},
    {detail::outline, "Outline", "an outline"},
    {detail::accent, "Main button", "the main button"},
    {detail::on_accent, "Text on the main button", "the main button's text"},
    {detail::accent_hover, "Main button under the pointer", "the main button under the pointer"},
    {detail::accent_active, "Main button, pressed", "the pressed main button"},
    {detail::accent_tint, "Note", "a note"},
    {detail::accent_text, "Link", "a link"},
    {detail::second, "Second button", "the second button"},
    {detail::on_second, "Text on the second button", "the second button's text"},
    {detail::second_hover, "Second button under the pointer",
     "the second button under the pointer"},
    {detail::second_active, "Second button, pressed", "the pressed second button"},
    {detail::second_tint, "Second note", "the second note"},
    {detail::second_text, "Text in the second color", "text in the second color"},
    {detail::third, "Third button", "the third button"},
    {detail::on_third, "Text on the third button", "the third button's text"},
    {detail::third_hover, "Third button under the pointer", "the third button under the pointer"},
    {detail::third_active, "Third button, pressed", "the pressed third button"},
    {detail::third_tint, "Third note", "the third note"},
    {detail::third_text, "Text in the third color", "text in the third color"},
    {detail::focus, "Keyboard ring", "the keyboard ring"},
    {detail::success, "Success", "success"},
    {detail::on_success, "Text on success", "text on success"},
    {detail::success_tint, "Success, quiet", "the quiet success"},
    {detail::success_text, "Success as text", "success as text"},
    {detail::warning, "Warning", "warning"},
    {detail::on_warning, "Text on a warning", "text on a warning"},
    {detail::warning_tint, "Warning, quiet", "the quiet warning"},
    {detail::warning_text, "Warning as text", "warning as text"},
    {detail::danger, "Danger button", "the danger button"},
    {detail::on_danger, "Text on the danger button", "the danger button's text"},
    {detail::danger_hover, "Danger button under the pointer",
     "the danger button under the pointer"},
    {detail::danger_active, "Danger button, pressed", "the pressed danger button"},
    {detail::danger_tint, "Danger, quiet", "the quiet danger"},
    {detail::danger_text, "Danger as text", "danger as text"},
    {detail::info, "Information", "information"},
    {detail::on_info, "Text on information", "text on information"},
    {detail::info_tint, "Information, quiet", "the quiet information"},
    {detail::info_text, "Information as text", "information as text"},
};

// The role with a name as a style sheet writes it, of those above: the only roles that a link or
// the page can name. Those of the third color are here too when the theme has none.
[[nodiscard]] constexpr const named_role* find_role(std::string_view name) noexcept {
  for (const named_role& each : named_roles)
    if (each.who.name == name)
      return &each;
  return nullptr;
}

// Its words among the roles of one part, whose name stands beside them: "Pressed".
[[nodiscard]] constexpr std::string_view brief(const named_role& each) noexcept {
  const std::string_view name = each.who.name;
  return name.starts_with("on-")     ? "Its text"
         : name.ends_with("-hover")  ? "Under the pointer"
         : name.ends_with("-active") ? "Pressed"
                                     : each.words;
}

} // namespace studio
