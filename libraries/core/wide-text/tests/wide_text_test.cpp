// The suite with the limb that the target has.
#define WIDE_SUITE "wide-text"
#if defined(__SIZEOF_INT128__)
#define WIDE_TEXT_LIMB_BITS 64u
#else
#define WIDE_TEXT_LIMB_BITS 32u
#endif
#include "wide_text_tests.hpp"
