// The runtime's ends of throw-trace's capture on Linux (linux.hpp): `__real___cxa_throw`
// and `__real___cxa_allocate_exception`, each the C++ runtime's definition, looked up once.
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <typeinfo>
#include <unistd.h>
#include <vtr/throw_trace/linux.hpp>

// The capture's entry points (libraries/core/throw-trace's src/capture.cpp), which the
// program's link also names `__cxa_throw` and `__cxa_allocate_exception` (CMakeLists.txt,
// vtr_throw_trace_linux_capture): the addresses a lookup must not answer. And a
// sanitizer's interceptor of the throw, defined only in a program built with compiler-rt's
// ASan or TSan (weak: null in every other).
// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the ABI's names
extern "C" {
[[noreturn]] void __wrap___cxa_throw(void* object, std::type_info* type, void (*destroy)(void*));
void* __wrap___cxa_allocate_exception(std::size_t size) noexcept;
[[gnu::weak]] void __interceptor___cxa_throw(void* object, std::type_info* type,
                                             void (*destroy)(void*));
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace vtr::throw_trace::linux_runtime {

void* next_definition(const char* name, const void* self) noexcept {
  void* found = dlsym(RTLD_NEXT, name);
  if (found == nullptr)
    found = dlsym(RTLD_DEFAULT, name); // the caller's object is loaded after the runtime's
  return found == self ? nullptr : found;
}

namespace {

// No definition to forward to: nothing can be thrown, so the program stops. Uses only
// write(2), since anything that may throw or allocate could come back here.
[[noreturn]] void no_runtime(const char* name) noexcept {
  constexpr const char prefix[] = "throw-trace: no C++ runtime definition of ";
  (void)!write(STDERR_FILENO, prefix, sizeof prefix - 1);
  (void)!write(STDERR_FILENO, name, std::strlen(name));
  (void)!write(STDERR_FILENO, "\n", 1);
  std::abort();
}

} // namespace

void* definition_or_abort(const char* name, const void* self) noexcept {
  void* found = next_definition(name, self);
  if (found == nullptr)
    no_runtime(name);
  return found;
}

namespace {

using throw_function = void (*)(void*, std::type_info*, void (*)(void*));
using allocate_function = void* (*)(std::size_t);

// The runtime's definitions, null until the first call resolves them.
std::atomic<throw_function> runtime_throw{nullptr};
std::atomic<allocate_function> runtime_allocate{nullptr};

// The definition of `name` the program's own (at `self`) hides, resolved at the first
// call and kept in `cache`.
template <class F>
F resolved(std::atomic<F>& cache, const char* name, const void* self) noexcept {
  F found = cache.load(std::memory_order_acquire);
  if (found != nullptr)
    return found;
  found = reinterpret_cast<F>(definition_or_abort(name, self));
  cache.store(found, std::memory_order_release);
  return found;
}

} // namespace

} // namespace vtr::throw_trace::linux_runtime

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
// The capture's throw, once the stack is recorded: the runtime's, through a sanitizer's
// interceptor when the program has one (it reaches the runtime's itself).
extern "C" [[noreturn]] void __real___cxa_throw(void* object, std::type_info* type,
                                                void (*destroy)(void*)) {
  using namespace vtr::throw_trace::linux_runtime;
  if (__interceptor___cxa_throw != nullptr)
    __interceptor___cxa_throw(object, type, destroy);
  else
    resolved(runtime_throw, "__cxa_throw",
             reinterpret_cast<const void*>(&__wrap___cxa_throw))(object, type, destroy);
  __builtin_unreachable();
}

// The capture's allocation: the runtime's.
extern "C" void* __real___cxa_allocate_exception(std::size_t size) noexcept {
  using namespace vtr::throw_trace::linux_runtime;
  return resolved(runtime_allocate, "__cxa_allocate_exception",
                  reinterpret_cast<const void*>(&__wrap___cxa_allocate_exception))(size);
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)
