// throw-trace-linux: which definition a lookup answers, and that a program linked with the
// capture reaches the C++ runtime's throw and allocation through it (libstdc++.so's own
// throws included).
#include <cstddef>
#include <dlfcn.h>
#include <new>
#include <stdexcept>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/linux.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace runtime = vtr::throw_trace::linux_runtime;

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the ABI's names
extern "C" {
// Defined only by this executable and exported (CMakeLists.txt): no object after it in
// the search order has it.
[[gnu::visibility("default"), gnu::used, gnu::noinline]] void vtr_throw_trace_linux_probe() {
  asm volatile("");
}
[[noreturn]] void __wrap___cxa_throw(void* object, std::type_info* type, void (*destroy)(void*));
void* __wrap___cxa_allocate_exception(std::size_t size) noexcept;
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace {

// The file name of the object holding `address`, or empty.
std::string_view object_of(const void* address) {
  Dl_info info{};
  if (dladdr(address, &info) == 0 || info.dli_fname == nullptr)
    return {};
  return info.dli_fname;
}

// libstdc++.so's own throws, each from inside the library.
[[gnu::noinline]] int call_at(const std::vector<int>& v) {
  const int got = v.at(5);
  asm volatile("");
  return got;
}
int (*volatile call_at_fn)(const std::vector<int>&) = call_at;
[[gnu::noinline]] void throw_bad_alloc() { std::__throw_bad_alloc(); }
void (*volatile throw_bad_alloc_fn)() = throw_bad_alloc;

} // namespace

TEST_CASE("throw-trace-linux: the runtime's __cxa_throw is found in the shared C++ runtime") {
  void* found =
      runtime::next_definition("__cxa_throw", reinterpret_cast<const void*>(&__wrap___cxa_throw));
  REQUIRE(found != nullptr);
  CHECK(found != reinterpret_cast<void*>(&__wrap___cxa_throw));
  // The program's own definition is the capture's: the one the dynamic linker binds.
  CHECK(dlsym(RTLD_DEFAULT, "__cxa_throw") == reinterpret_cast<void*>(&__wrap___cxa_throw));
  CHECK(object_of(found).find("libstdc++") != std::string_view::npos);
}

TEST_CASE("throw-trace-linux: the runtime's __cxa_allocate_exception is found beside it") {
  void* found = runtime::next_definition(
      "__cxa_allocate_exception", reinterpret_cast<const void*>(&__wrap___cxa_allocate_exception));
  REQUIRE(found != nullptr);
  CHECK(object_of(found).find("libstdc++") != std::string_view::npos);
}

TEST_CASE(
    "throw-trace-linux: a name defined only before the caller is found by the default search") {
  void* found = runtime::next_definition("vtr_throw_trace_linux_probe", nullptr);
  CHECK(found == reinterpret_cast<void*>(&vtr_throw_trace_linux_probe));
}

TEST_CASE("throw-trace-linux: the caller's own definition is never the answer") {
  CHECK(runtime::next_definition("vtr_throw_trace_linux_probe",
                                 reinterpret_cast<const void*>(&vtr_throw_trace_linux_probe)) ==
        nullptr);
}

TEST_CASE("throw-trace-linux: a name no object defines is not found") {
  CHECK(runtime::next_definition("vtr_throw_trace_linux_no_such_function", nullptr) == nullptr);
}

TEST_CASE(
    "throw-trace-linux: vector::at's throw from inside libstdc++.so is caught with its trace") {
  const std::vector<int> empty;
  bool caught = false;
  const auto before = vtr::throw_trace::counters().thrown;
  try {
    (void)call_at_fn(empty);
  } catch (const std::out_of_range& e) {
    caught = true;
    const auto r = vtr::throw_trace::find(e);
    REQUIRE(r.has_value());
    CHECK(r->count >= 2);
  }
  CHECK(caught);
  CHECK_EQ(vtr::throw_trace::counters().thrown - before, 1u);
}

TEST_CASE("throw-trace-linux: bad_alloc thrown inside libstdc++.so is caught with its trace") {
  bool caught = false;
  try {
    throw_bad_alloc_fn();
  } catch (const std::bad_alloc& e) {
    caught = true;
    CHECK(vtr::throw_trace::find(e).has_value());
  }
  CHECK(caught);
}
