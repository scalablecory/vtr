// Programs that must not compile, each for the reason that its test expects to read in the
// compiler's message (CMakeLists.txt). Cases 0, 12, 14 and 18 compile.
#include <vtr/theme/checked.hpp>
#include <vtr/theme/css.hpp>
#if VTR_CASE == 14 || VTR_CASE == 15
#include <vtr/theme/unrounded.hpp>
#endif

namespace theme = vtr::theme;
using namespace theme::roles;

// `inline`: each case uses some of these.
inline constexpr theme::role track{"track"}, nowhere{"nowhere"};
constexpr theme::role_set lane{"lane", 4};

#if VTR_CASE == 0
constexpr auto look = theme::from(0x6d28d9)
                          .add(track, theme::mix(surface, text, 0.08).carries(text))
                          .add(lane, theme::categories().readable_on(track, theme::for_marks))
                          .expect(0x7d9e8796);
// Remarks are refused where there are any: this theme has one, in the dark.
constexpr auto quiet = theme::from(0x6d28d9).no_remarks();
[[maybe_unused]] constexpr theme::checked<quiet, theme::light> quiet_colors;
#elif VTR_CASE == 18                   // compiles: two more numbers
// The fingerprint is that of the seeds, also where an override changes what follows from them.
// A page and a danger of one's own are ordinary things to ask.
constexpr auto changed = theme::from(0x6d28d9)
                             .with(theme::light, ground, 0xffffff)
                             .with(theme::dark, ground, 0x282a36)
                             .with(danger, 0xff5555)
                             .expect(0x7d9e8796);
[[maybe_unused]] constexpr theme::checked<changed> changed_colors;
// It has a third color where the recipe asks for one: another number than with two.
constexpr auto look = theme::from(0xdc2626).partner(0x0ea5e9).third().expect(0x96cc2e08);
#elif VTR_CASE == 12 || VTR_CASE == 14 // compiles, and so does its style sheet in oklch()
// Much for one constant expression: at this contrast most colors move, with a green brand
// `info` too, and eight colors to keep clear of leave a set few hues.
constexpr theme::role_set eight{"eight", 8};
constexpr auto look =
    theme::from(0x00ff00)
        .contrast(theme::level::high)
        .add(track, theme::mix(surface, text, 0.1).carries({text, text_soft}))
        .add(lane, theme::categories()
                       .clear_of({danger, success, warning, info, accent, second, brand, partner})
                       .readable_on({surface, raised, ground, track}))
        .add(eight, theme::distinct().clear_of(danger).readable_on({surface, track}));
#elif VTR_CASE == 1 || VTR_CASE == 15  // an override that is hard to read
constexpr auto look = theme::from(0x6d28d9).with(text_soft, 0x9a9a9a);
#elif VTR_CASE == 2  // a member of a set of the program's own, against the promise of its rule
constexpr auto look = theme::from(0x6d28d9)
                          .add(track, theme::mix(surface, text, 0.08))
                          .add(lane, theme::categories().readable_on(track, theme::for_marks))
                          .with(lane[2], 0xf0c040);
#elif VTR_CASE == 5  // seeds that no longer give what they gave
constexpr auto look = theme::from(0x6d28d9).expect(0x12345678);
#elif VTR_CASE == 6  // a color with seven digits
constexpr auto look = theme::from(0x16d28d9);
#elif VTR_CASE == 7  // wrong in the mode that the program never reads
constexpr auto look = theme::from(0x6d28d9).with(theme::dark, text, 0x222222);
#elif VTR_CASE == 10 // a remark, in a recipe that wants none; USAGE.md quotes the message
constexpr auto look = theme::from(0x6d28d9).no_remarks();
#elif VTR_CASE == 11 // a rule that names a role that was never added
constexpr auto look =
    theme::from(0x6d28d9).add(lane, theme::categories().readable_on(track, theme::for_marks));
#elif VTR_CASE == 13 // more colors than there is room for
constexpr auto look = theme::from(0x6d28d9).add(theme::role_set{"many", 80}, theme::distinct());
#elif VTR_CASE == 16 // the one harmony that has no third color
constexpr auto look = theme::from(0x6d28d9).partner(theme::harmony::complement).third();
#elif VTR_CASE == 17 // a role of the third color, in a theme that did not ask for one
constexpr auto look = theme::from(0x6d28d9).with(third_text, 0x123456);
#elif VTR_CASE == 9  // one mode, read without an object
constexpr auto look = theme::from(0x6d28d9).with(theme::dark, text, 0x222222);
constexpr theme::hex unread = theme::checked<look, theme::dark>::colors.value[0];
#else
constexpr auto look = theme::from(0x6d28d9).add(lane, theme::categories());
#endif

#if VTR_CASE == 14 || VTR_CASE == 15
constexpr theme::unrounded<look> colors;
#elif VTR_CASE != 9
constexpr theme::checked<look> colors;
#endif

#if VTR_CASE == 0
inline constexpr theme::hex fill = colors[accent][theme::light];
inline constexpr auto sheet = theme::css_sheet<colors, accent, track, lane>;
#elif VTR_CASE == 3 // a role that the theme does not have
constexpr theme::hex missing = colors[track][theme::light];
#elif VTR_CASE == 4 // a member past the end of a set
constexpr theme::hex fifth = colors[lane[4]][theme::light];
#elif VTR_CASE == 8 // a style sheet of a role that the theme does not have
constexpr auto sheet = theme::css_sheet<colors, accent, nowhere>;
#elif VTR_CASE == 14
inline constexpr auto sheet = theme::css_sheet<colors>;
#endif
