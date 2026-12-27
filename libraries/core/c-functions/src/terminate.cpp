// std::terminate as a panic: where an exception that nobody caught ends, and a noexcept function
// that throws. Weak, and in a file of its own: a program that has its own does not link this.
#include <vtr/core/panic.hpp>

#if !__STDC_HOSTED__
namespace std {
[[gnu::weak]] void terminate() noexcept { vtr_panic_handler("std::terminate", "", 0); }
} // namespace std
#endif
