// The engine for an effect in the test's own program. A source of its own: only a program that
// has an effect can link it.
#include "testing_engine.hpp"

namespace vtr::audio_effect::testing {
engine::engine()
    : engine(new inside(GetModuleHandleA(nullptr), DllGetClassObject,
                        windows::guid_of(detail::the_effect.id))) {}
} // namespace vtr::audio_effect::testing
