// How unrounded.hpp chooses, for each color of a theme, between the decimals of what a rule
// asked for and those of the hex it was rounded to.
#pragma once

#include <vtr/theme/detail/derivation.hpp>
#include <vtr/theme/detail/examination.hpp>
#include <vtr/theme/hex.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>
#include <vtr/theme/shade.hpp>

namespace vtr::theme::detail {

// A hex that keeps the tone it was rounded from. The rules read the hex, so a theme derived
// with it has the colors of the plain one.
struct traced_hex {
  hex value{};
  tone before{};
  bool from_tone = false; // a color that was given, white and black have only the hex

  constexpr traced_hex() = default;
  constexpr explicit traced_hex(hex given) noexcept : value(given) {}

  [[nodiscard]] static constexpr traced_hex fitted(const tone& wanted) noexcept {
    traced_hex out;
    out.before = cut_to_srgb(wanted);
    out.value = hex::rounded(out.before);
    out.from_tone = true;
    return out;
  }
  // A color given as finer than a hex, or the nearest that sRGB has to it.
  constexpr explicit traced_hex(const given_color& given) noexcept : value(given.value) {
    if (given.fine) {
      before = given.in<shade>().exact();
      from_tone = true;
    }
  }
  template <class Space>
  [[nodiscard]] constexpr auto as() const noexcept {
    return value.as<Space>();
  }
  friend constexpr tone tone_of(const traced_hex& of) noexcept {
    return vtr::theme::tone_of(of.value);
  }
  friend constexpr double luminance(const traced_hex& of) noexcept {
    return vtr::theme::luminance(of.value);
  }
};

// Starts from what the rules asked for, and takes the findings that this brings back: the
// examination runs on the decimals, and of each pair that it names one color goes back to its
// hex. The theme of hex passes, so this ends.
struct settling {
  using examination = detail::examination<shade, true>;
  // More than any theme was seen to take (the README has how many).
  static constexpr int most_rounds = 8;

  basic_palette<shade> colors{};
  hex plain[palette::most]{};
  bool finer[palette::most]{}; // still what the rule asked for
  bool done = false;

  constexpr explicit settling(const basic_palette<traced_hex>& from) noexcept {
    colors.count = from.count;
    colors.shown = from.shown;
    colors.wanted = from.wanted;
    colors.dropped = from.dropped;
    for (int i = 0; i < from.count; ++i) {
      const traced_hex& each = from.value[i];
      colors.who[i] = from.who[i];
      plain[i] = each.value;
      colors.value[i] = shade(each.value);
      if (!each.from_tone)
        continue;
      if (const shade exact(each.before); exact.rounded() == each.value) {
        colors.value[i] = exact;
        finer[i] = true;
      }
    }
  }

  // One round, given what an examination of `colors` found.
  constexpr void take(const recipe& from, const examination::report& found) noexcept {
    bool back[palette::most]{}; // in this round
    bool changed = false;
    for (const auto& each : found) {
      const int a = colors.index(each.first), b = colors.index(each.second);
      if (a < 0 || b < 0 || back[a] || back[b])
        continue;
      if (finer[a] || finer[b]) {
        const int which = finer[a] ? a : b;
        give_back(which);
        changed = back[which] = true;
      } else if (each.what == finding_kinds::kind::contrast &&
                 contrast(plain[a], plain[b]) >= each.needed) {
        // The last digit of the two decimals: one such digit more of contrast.
        const int which = is_given(from, a) ? b : a;
        if (!is_given(from, which) && widen(which, which == a ? b : a))
          changed = back[which] = true;
      }
    }
    if (!changed && found.more > 0) // the rest is not known: no more of this
      changed = give_all_back();
    done = !changed;
  }
  constexpr bool give_all_back() noexcept {
    bool any = false;
    for (int i = 0; i < colors.count; ++i)
      if (finer[i]) {
        give_back(i);
        any = true;
      }
    return any;
  }

private:
  constexpr void give_back(int which) noexcept {
    colors.value[which] = shade(plain[which]);
    finer[which] = false;
  }
  constexpr bool is_given(const recipe& from, int which) const noexcept {
    const role& who = colors.who[which];
    return who == roles::brand || (who == roles::partner && from.has_second) ||
           (who == roles::other_partner && from.third_from == third_color::given) ||
           from.replacement_of(who, colors.shown) != nullptr;
  }
  // Moves a color away from another by the last digit of its lightness.
  constexpr bool widen(int which, int other) noexcept {
    shade next = colors.value[which];
    next.lightness += luminance(next) >= luminance(colors.value[other]) ? 1 : -1;
    if (next.lightness < 0 || next.lightness > shade::lightness_unit ||
        next.rounded() != plain[which])
      return false;
    colors.value[which] = next;
    return true;
  }
};

} // namespace vtr::theme::detail
