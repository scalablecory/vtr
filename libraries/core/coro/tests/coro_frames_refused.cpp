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
class private_owner {
  A* frames;
  A& coroutine_frame_allocator() const noexcept { return *frames; }

public:
  explicit private_owner(A& a) : frames(&a) {}
  vtr::task<int> member() { co_return 1; }
};
template <class A>
struct owner_with_argument {
  A* frames;
  A& coroutine_frame_allocator(int) const noexcept { return *frames; }
  vtr::task<int> member() { co_return 1; }
};
template <class A>
struct owner_with_constraint {
  A* frames;
  A& coroutine_frame_allocator() const noexcept
    requires(sizeof(A) > 1024)
  {
    return *frames;
  }
  vtr::task<int> member() { co_return 1; }
};

// Objects that name no allocator, of every kind of class that the search for the name could
// trip over: their coroutines compile, and take the default pool.
struct last final {
  vtr::task<int> member() { co_return 1; }
};
union either {
  int number;
  vtr::task<int> member() { co_return 1; }
};
struct abstract {
  virtual void f() = 0;
  vtr::task<int> member() { co_return 1; }

protected:
  virtual ~abstract() = default;
};
class kept {
  virtual ~kept() = default; // nothing can derive from it

public:
  vtr::task<int> member() const { co_return 1; }
};
struct unfinished;
vtr::task<int> of_unfinished(unfinished&) { co_return 1; }
vtr::task<int> of_number(int x) { co_return x; }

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
  (void)last{}.member();
  (void)either{1}.member();
  (void)&abstract::member;
  (void)&kept::member;
  (void)&of_unfinished;
  (void)of_number(1);
  (void)[]()->vtr::task<int> { co_return 1; }
  ();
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
#elif VTR_CASE == 8
  (void)owner_by_value<good>{}.member();
#elif VTR_CASE == 9
  good a;
  (void)private_owner<good>(a).member();
#elif VTR_CASE == 10
  good a;
  (void)owner_with_argument<good>{&a}.member();
#else
  good a;
  (void)owner_with_constraint<good>{&a}.member();
#endif
}
