// Programs that must not compile, each for the reason that its test expects to read in the
// compiler's message (CMakeLists.txt). Case 0 compiles.
#include <vtr/theme/checked.hpp>
#include <vtr/theme/css.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr theme::role track{"track"}, nowhere{"nowhere"};
constexpr theme::role_set lane{"lane", 4};

#if VTR_CASE == 0
constexpr auto look = theme::from(0x6d28d9)
                          .add(track, theme::mix(surface, text, 0.08))
                          .add(lane, theme::categories().readable_on(track, theme::for_marks))
                          .expect(0x1d2a6085);
// The fingerprint is that of the seeds, also where an override changes what follows from them.
constexpr auto changed = theme::from(0x6d28d9).with(danger, 0x7a0019).expect(0x1d2a6085);
constexpr theme::checked<changed> changed_colors;
#elif VTR_CASE == 1 // an override that is hard to read
constexpr auto look = theme::from(0x6d28d9).with(text_soft, 0x9a9a9a);
#elif VTR_CASE == 2 // a member of a set of the program's own, against the promise of its rule
constexpr auto look = theme::from(0x6d28d9)
                          .add(track, theme::mix(surface, text, 0.08))
                          .add(lane, theme::categories().readable_on(track, theme::for_marks))
                          .with(lane[2], 0xf0c040);
#elif VTR_CASE == 5 // seeds that no longer give what they gave
constexpr auto look = theme::from(0x6d28d9).expect(0x12345678);
#elif VTR_CASE == 6 // a color with seven digits
constexpr auto look = theme::from(0x16d28d9);
#elif VTR_CASE == 7 // wrong in the mode that the program never reads
constexpr auto look = theme::from(0x6d28d9).with(theme::dark, text, 0x222222);
#elif VTR_CASE == 9 // one mode, read without an object
constexpr auto look = theme::from(0x6d28d9).with(theme::dark, text, 0x222222);
constexpr theme::hex unread = theme::checked<look, theme::dark>::colors.value[0];
#else
constexpr auto look = theme::from(0x6d28d9).add(lane, theme::categories());
#endif

#if VTR_CASE != 9
constexpr theme::checked<look> colors;
#endif

#if VTR_CASE == 0
constexpr theme::hex fill = colors[accent][theme::light];
constexpr auto sheet = theme::css_sheet<colors, accent, track, lane>;
#elif VTR_CASE == 3 // a role that the theme does not have
constexpr theme::hex missing = colors[track][theme::light];
#elif VTR_CASE == 4 // a member past the end of a set
constexpr theme::hex fifth = colors[lane[4]][theme::light];
#elif VTR_CASE == 8 // a style sheet of a role that the theme does not have
constexpr auto sheet = theme::css_sheet<colors, accent, nowhere>;
#endif
