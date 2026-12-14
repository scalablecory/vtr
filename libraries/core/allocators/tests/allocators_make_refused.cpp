// Must not compile for VTR_CASE 1 and 2 (allocators_make_refused_N in CMakeLists.txt): an
// arena runs no destructor, so make<T> and make_array<T> refuse a type that has one. Case 0
// (a trivially destructible type) must compile.
#include <array>
#include <vtr/allocators/arena.hpp>

namespace {
struct owns {
  ~owns() {} // NOLINT(modernize-use-equals-default): not trivial, on purpose
};
} // namespace

int main() {
  alignas(16) std::array<std::byte, 64> room{};
  vtr::alloc::span_arena arena(room);
#if VTR_CASE == 0
  return arena.make<int>(1) != nullptr ? 0 : 1;
#elif VTR_CASE == 1
  return arena.make<owns>() != nullptr ? 0 : 1;
#else
  return arena.make_array<owns>(2).empty() ? 1 : 0;
#endif
}
