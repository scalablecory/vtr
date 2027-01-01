// Must not compile for VTR_CASE 1 to 3 (arena_make_refused_N in CMakeLists.txt): an arena
// runs no destructor, so make<T>, make_array<T> and arena_vector<T> refuse a type that has
// one. Case 0 (a trivially destructible type) must compile.
#include <array>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_vector.hpp>

namespace {
struct owns {
  ~owns() {} // NOLINT(modernize-use-equals-default): not trivial, on purpose
};
} // namespace

int main() {
  alignas(16) std::array<std::byte, 256> room{};
  vtr::alloc::arena arena(room);
#if VTR_CASE == 0
  vtr::alloc::arena_vector<int> list(arena);
  list.push_back(*arena.make<int>(1));
  return list.size() == 1 ? 0 : 1;
#elif VTR_CASE == 1
  return arena.make<owns>() != nullptr ? 0 : 1;
#elif VTR_CASE == 2
  return arena.make_array<owns>(2).empty() ? 1 : 0;
#else
  vtr::alloc::arena_vector<owns> list(arena);
  return list.empty() ? 1 : 0;
#endif
}
