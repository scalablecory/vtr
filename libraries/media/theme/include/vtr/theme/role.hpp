// Roles: what a color is for. The library's own are below; a program names its own the same
// way, and nothing tells the two apart afterwards:
//
//   inline constexpr theme::role track{"track"};       // one color
//   inline constexpr theme::role_set lane{"lane", 8};  // eight, lane[0] to lane[7]
//
// The name is what a style sheet (--track, --lane-0) and the message of a failed check show.
#pragma once

#include <string_view>

namespace vtr::theme {

// The name of one color of a theme, or of one member of a set. The characters must outlive
// the role: a string literal does.
struct role {
  static constexpr int single = -1;

  std::string_view name;
  int member = single; // which one of a set

  constexpr role() = default;
  explicit constexpr role(std::string_view words, int which = single)
      : name(words), member(which) {}

  friend constexpr bool operator==(const role&, const role&) = default;
};

// `count` colors of equal rank under one name, at least one.
struct role_set {
  std::string_view name;
  int count = 1;

  constexpr role_set(std::string_view words, int size) : name(words), count(size < 1 ? 1 : size) {}

  // Member `which`, from 0; one outside the set is a role that no theme has.
  [[nodiscard]] constexpr role operator[](int which) const noexcept { return role{name, which}; }
  // The name alone: in a rule for another set, member by member; in a requirement, each.
  constexpr operator role() const noexcept { return role{name}; }
};

// The roles every theme has, and those of a third color, which some have. The names are short, and
// `using namespace theme::roles` brings in words like `text`, `second` and `focus`: where a program
// has one of its own, write roles::text instead.
namespace roles {

// The color the theme was made from, and its partner across the wheel, exactly as given.
inline constexpr role brand{"brand"}, partner{"partner"};
// The other partner, in a theme that asks for a third color (recipe::third) and in no other.
inline constexpr role other_partner{"other-partner"};

// What things lie on, from the back to the front: the page, a card, a menu above the card.
inline constexpr role ground{"ground"}, surface{"surface"}, raised{"raised"};
// A line that divides, which nobody has to see; the outline of a field or a control, which
// everybody has to.
inline constexpr role border{"border"}, outline{"outline"};
// Text in three strengths, each readable on all three surfaces; and what is switched off,
// which is not meant to be.
inline constexpr role text{"text"}, text_soft{"text-soft"}, text_faint{"text-faint"};
inline constexpr role disabled{"disabled"};

// Fills with their text, and the same hue as text on a surface and as a quiet background.
// `accent` is for the one thing to do next, `second` for what goes beside it.
inline constexpr role accent{"accent"}, on_accent{"on-accent"}, accent_hover{"accent-hover"},
    accent_active{"accent-active"}, accent_text{"accent-text"}, accent_tint{"accent-tint"};
inline constexpr role second{"second"}, on_second{"on-second"}, second_hover{"second-hover"},
    second_active{"second-active"}, second_text{"second-text"}, second_tint{"second-tint"};
// For what belongs to neither: a tag, a third kind of thing. Also only where it was asked for.
inline constexpr role third{"third"}, on_third{"on-third"}, third_hover{"third-hover"},
    third_active{"third-active"}, third_text{"third-text"}, third_tint{"third-tint"};
// The ring around what the keyboard is on.
inline constexpr role focus{"focus"};

// How things went. They differ in lightness as well as in hue, and still want a word or a
// shape beside them.
inline constexpr role success{"success"}, on_success{"on-success"}, success_text{"success-text"},
    success_tint{"success-tint"};
inline constexpr role warning{"warning"}, on_warning{"on-warning"}, warning_text{"warning-text"},
    warning_tint{"warning-tint"};
inline constexpr role danger{"danger"}, on_danger{"on-danger"}, danger_hover{"danger-hover"},
    danger_active{"danger-active"}, danger_text{"danger-text"}, danger_tint{"danger-tint"};
inline constexpr role info{"info"}, on_info{"on-info"}, info_text{"info-text"},
    info_tint{"info-tint"};

} // namespace roles

} // namespace vtr::theme
