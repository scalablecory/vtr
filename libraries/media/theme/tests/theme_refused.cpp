// Programs that must not compile, each for the reason that its test expects to read in the
// compiler's message (CMakeLists.txt). Case 0 compiles.
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr theme::role track{"track"};
constexpr theme::role_set lane{"lane", 4};

#if VTR_CASE == 0
constexpr auto look = theme::from(0x6d28d9)
                          .add(track, theme::mix(surface, text, 0.08))
                          .add(lane, theme::categories().readable_on(track, theme::for_marks));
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
#else
constexpr auto look = theme::from(0x6d28d9).add(lane, theme::categories());
#endif

constexpr theme::checked<look, theme::light> day;
constexpr theme::hex fill = day[accent];

#if VTR_CASE == 3 // a role that the theme does not have
constexpr theme::hex missing = day[track];
#elif VTR_CASE == 4 // a member past the end of a set
constexpr theme::hex fifth = day[lane[4]];
#endif
