// What a theme must satisfy, as values. Every theme has the library's own requirements
// (core_requirements in core_rules.hpp); a recipe adds the program's:
//
//   contrast(lane, track, for_marks)   // WCAG 2's ratio, each lane against the track
//   apart(lane, 0.05)                  // the two most alike, in Oklab, for every vision
//   in_order({ground, surface, raised})// lightness only rises, or only falls
//
// A role_set stands for each of its members.
#pragma once

#include <vtr/theme/role.hpp>
#include <vtr/theme/rule.hpp>

namespace vtr::theme {

// One thing that must hold between roles. Made by the functions below.
struct requirement {
  // Which of the functions below made it.
  enum class kind { contrast, apart, seen, order };

  kind what = kind::contrast;
  role first{};
  few_roles others{};  // contrast: the grounds; apart: the others, or none for within `first`
  ratio least{1.0};    // contrast
  double distance = 0; // apart and seen
};

// `value` has a contrast of at least `least` on each of `grounds`.
[[nodiscard]] constexpr requirement contrast(role value, few_roles grounds,
                                             ratio least = for_text) noexcept {
  return {requirement::kind::contrast, value, grounds, least, 0};
}

// `value` is at least `distance` from each of `others` in Oklab, to normal, protan, deutan and
// tritan vision. 0.02 can just be told apart side by side; 0.05 at a glance.
[[nodiscard]] constexpr requirement apart(role value, few_roles others, double distance) noexcept {
  return {requirement::kind::apart, value, others, 1.0, distance};
}
// The members of a set are that far from each other.
[[nodiscard]] constexpr requirement apart(role_set set, double distance) noexcept {
  return {requirement::kind::apart, role{set.name}, {}, 1.0, distance};
}

// `value` lies on each of `grounds` and differs from it by `distance` in Oklab, to normal
// vision.
[[nodiscard]] constexpr requirement seen(role value, few_roles grounds, double distance) noexcept {
  return {requirement::kind::seen, value, grounds, 1.0, distance};
}

// Each role is lighter than the one before it, or each is darker.
[[nodiscard]] constexpr requirement in_order(few_roles roles) noexcept {
  return {requirement::kind::order, roles.count > 0 ? roles.list[0] : role{}, roles, 1.0, 0};
}

} // namespace vtr::theme
