// Programs with a theme for wider screens that must not compile, each for the reason that its
// test expects to read in the compiler's message (CMakeLists.txt). Cases 0 to 2, 10
// and 11 compile.
#include <vtr/theme/css.hpp>
#include <vtr/theme/unrounded.hpp>
#include <vtr/theme/wide.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

// `inline`: each case uses some of these.
inline constexpr theme::role track{"track"};
inline constexpr theme::role_set lane{"lane", 4}, eight{"eight", 8};
inline constexpr theme::css_options pixel{.wide_pixel = true}, on_hdr{.rec2020_on_hdr = true};

#if VTR_CASE == 0 // whole sheets with both options
constexpr auto look = theme::from(theme::oklch(0.70165, 0.31871, 158.12));
#elif VTR_CASE <= 2
// Much for one constant expression, in each gamut: at this contrast most colors move, with a
// green brand `info` too, and eight colors to keep clear of leave a set few hues.
constexpr auto look =
    theme::from(VTR_CASE == 1 ? theme::p3(0x00ff00) : theme::rec2020(0x00ff00))
        .contrast(theme::level::high)
        .add(track, theme::mix(surface, text, 0.1).carries({text, text_soft}))
        .add(lane, theme::categories()
                       .clear_of({danger, success, warning, info, accent, second, brand, partner})
                       .readable_on({surface, raised, ground, track}))
        .add(eight, theme::distinct().clear_of(danger).readable_on({surface, track}));
#elif VTR_CASE == 3  // a color that is hard to read only where a screen has more colors
constexpr auto look = theme::from(0x6d28d9).with(theme::dark, accent_text, theme::p3(0x109d4a));
#elif VTR_CASE == 4  // a color that no screen has
constexpr auto look = theme::from(theme::oklch(0.7, 0.5, 158));
#elif VTR_CASE == 5  // seeds that give other wide colors than they gave: the number of sRGB's alone
constexpr auto look = theme::from(theme::p3(0x00c26e)).expect(0x12345678);
#elif VTR_CASE <= 8  // sRGB's colors of a theme that has more
constexpr auto look = theme::from(theme::p3(0x00c26e));
#elif VTR_CASE == 10 // much for one constant expression: its `info` is moved where screens cut it
constexpr auto look = theme::from(theme::oklch(0.4016, 0.23086, 239.31))
                          .partner(theme::harmony::complement)
                          .contrast(theme::level::high);
#elif VTR_CASE == 11 // a third color beside all of it, which also has to step aside
constexpr auto look =
    theme::from(theme::rec2020(0x00ff00))
        .partner(theme::harmony::analogous)
        .third()
        .contrast(theme::level::high)
        .add(track, theme::mix(surface, third, 0.1).carries({text, text_soft}))
        .add(eight, theme::distinct().clear_of({danger, third}).readable_on({surface, track}));
#else
constexpr auto look = theme::from(0x6d28d9);
#endif

#if VTR_CASE == 0
constexpr theme::unrounded<look> colors;
#else
constexpr theme::checked<look> colors;
#endif

#if VTR_CASE <= 2
inline constexpr auto fill = theme::on<vtr::color::rec2020, colors>[accent][theme::light];
inline constexpr auto sheet = theme::css_sheet<colors>;
#endif
#if VTR_CASE == 0
inline constexpr theme::css_options both{.rec2020_on_hdr = true, .wide_pixel = true};
inline constexpr auto more = theme::css_sheet<colors, both>;
#elif VTR_CASE == 6
inline const auto length = theme::write_css({}, colors.in_light.colors, colors.in_dark.colors);
#elif VTR_CASE == 7
inline const auto length = theme::write_css_properties({}, colors.in_dark.colors);
#elif VTR_CASE == 8 // no colors beyond P3
inline constexpr auto sheet = theme::css_sheet<colors, on_hdr>;
#elif VTR_CASE == 9 // no colors beyond sRGB
inline constexpr auto sheet = theme::css_sheet<colors, pixel>;
#endif
