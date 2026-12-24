// Must not compile for VTR_CASE 1 and up (coro_frames_refused_N in CMakeLists.txt, with
// the message each must fail with): a coroutine that names something for its frame that is
// no alloc::allocator, in each of the places it can. Case 0, allocators in all of them,
// must compile.
#include <cstddef>
#include <tuple> // std::allocator_arg
#include <vtr/coro/task.hpp>

namespace {
struct good {
  void* allocate(std::size_t, std::size_t) noexcept { return nullptr; }
  void deallocate(void*, std::size_t, std::size_t) noexcept {}
  int state = 0;
};
struct no_deallocate { // as alloc::arena
  void* allocate(std::size_t, std::size_t) noexcept { return nullptr; }
};
struct no_alignment {
  void* allocate(std::size_t) noexcept { return nullptr; }
  void deallocate(void*, std::size_t, std::size_t) noexcept {}
};
struct throwing_allocate {
  void* allocate(std::size_t, std::size_t) { return nullptr; }
  void deallocate(void*, std::size_t, std::size_t) noexcept {}
};
struct throwing_deallocate {
  void* allocate(std::size_t, std::size_t) noexcept { return nullptr; }
  void deallocate(void*, std::size_t, std::size_t) {}
};

vtr::task<int> free_coroutine(std::allocator_arg_t, auto&, int x) { co_return x; }
struct object {
  vtr::task<int> member(std::allocator_arg_t, auto&) { co_return 1; }
};

template <class A>
struct owner {
  A* frames;
  A& coroutine_frame_allocator() const noexcept { return *frames; }
  vtr::task<int> member() { co_return 1; }
};
template <class A>
struct throwing_owner {
  A* frames;
  A& coroutine_frame_allocator() const { return *frames; }
  vtr::task<int> member() { co_return 1; }
};
template <class A>
struct owner_by_value {
  A coroutine_frame_allocator() const noexcept { return {}; }
  vtr::task<int> member() { co_return 1; }
};

template <class A>
void run_free() {
  A a;
  (void)free_coroutine(std::allocator_arg, a, 1);
}
template <class A>
void run_member() {
  A a;
  (void)object{}.member(std::allocator_arg, a);
}
template <class A>
void run_owner() {
  A a;
  (void)owner<A>{&a}.member();
}
} // namespace

int main() {
#if VTR_CASE == 0
  run_free<good>();
  run_member<good>();
  run_owner<good>();
  (void)owner_by_value<vtr::alloc::default_pool>{}.member(); // stateless: by value will do
#elif VTR_CASE == 1
  run_free<no_deallocate>();
#elif VTR_CASE == 2
  run_member<no_deallocate>();
#elif VTR_CASE == 3
  run_owner<no_deallocate>();
#elif VTR_CASE == 4
  run_free<no_alignment>();
#elif VTR_CASE == 5
  run_free<throwing_allocate>();
#elif VTR_CASE == 6
  run_member<throwing_deallocate>();
#elif VTR_CASE == 7
  good a;
  (void)throwing_owner<good>{&a}.member();
#else
  (void)owner_by_value<good>{}.member();
#endif
}
