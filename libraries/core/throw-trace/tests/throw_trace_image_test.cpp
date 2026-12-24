// Actual image capture and slot accessor over two real portable runtime pools. Only
// platform core selection and the final unwinder handoff are stand-ins; five image
// profiles independently exercise the actual ABI and unwinder.
#include <array>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <new>
#include <typeinfo>
#include <vtr/cxxabi/exception_slot.hpp>
#include <vtr/cxxabi/runtime.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/attach.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace {
unsigned running_core = 0;
std::array<vtr::cxxabi::core_state, 2> states;
struct handed_off {};
struct image_error : std::exception {};
} // namespace

namespace vtr::cxxabi {
core_state& this_core_state() noexcept { return states[running_core]; }
} // namespace vtr::cxxabi

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): runtime ABI
extern "C" unsigned vtr_cpu_index() noexcept { return running_core; }
extern "C" [[noreturn]] void vtr_panic_handler(const char*, const char*, unsigned) noexcept {
  std::abort();
}
extern "C" void* __real___cxa_allocate_exception(std::size_t size) noexcept {
  return vtr::cxxabi::allocate_exception(states[running_core], size);
}
extern "C" [[noreturn]] void __real___cxa_throw(void*, std::type_info*, void (*)(void*)) {
  // This host exception is not interposed; it only resumes the test after capture.
  throw handed_off{};
}
extern "C" void* __wrap___cxa_allocate_exception(std::size_t size) noexcept;
extern "C" [[noreturn]] void __wrap___cxa_throw(void*, std::type_info*, void (*)(void*));
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace {
image_error* capture_on(unsigned core) {
  running_core = core;
  states[core].core = core;
  void* object = __wrap___cxa_allocate_exception(sizeof(image_error));
  auto* error = new (object) image_error;
  void (*volatile capture)(void*, std::type_info*, void (*)(void*)) = __wrap___cxa_throw;
  try {
    capture(object, const_cast<std::type_info*>(&typeid(image_error)), nullptr);
  } catch (const handed_off&) {
  }
  return error;
}
void release_on(unsigned core, image_error* error) {
  running_core = core;
  error->~image_error();
  vtr::cxxabi::free_exception(states[core], error);
}
} // namespace

TEST_CASE("image capture: a later throw on another core preserves the original slot") {
  auto* first = capture_on(0);
  const auto original = vtr::throw_trace::find(*first);
  REQUIRE(original.has_value());
  REQUIRE(original->count != 0);
  auto* second = capture_on(1);
  const auto other = vtr::throw_trace::find(*second);
  REQUIRE(other.has_value());
  CHECK_EQ(other->object, second);
  running_core = 0;
  const auto retained = vtr::throw_trace::find(*first);
  REQUIRE(retained.has_value());
  CHECK_EQ(retained->object, first);
  CHECK_EQ(retained->count, original->count);
  for (std::size_t i = 0; i < retained->count; ++i)
    CHECK_EQ(retained->frames[i], original->frames[i]);
  release_on(0, first);
  release_on(1, second);
}

TEST_CASE("image capture: a record keeps the first chain it is given, and that it was cut") {
  auto* error = capture_on(0);
  const auto longer = [](void*, std::uintptr_t* out, bool& out_more) noexcept -> std::uint8_t {
    out[0] = 11;
    out[1] = 12;
    out_more = true;
    return 2;
  };
  const auto shorter = [](void*, std::uintptr_t* out, bool&) noexcept -> std::uint8_t {
    out[0] = 21;
    return 1;
  };
  vtr::throw_trace::detail::attach_awaited(error, nullptr, longer);
  vtr::throw_trace::detail::attach_awaited(error, nullptr, shorter);
  const auto found = vtr::throw_trace::find(*error);
  REQUIRE(found.has_value());
  CHECK_EQ(found->awaited, 2U);
  CHECK_EQ(found->awaiters[0], 11U);
  CHECK_EQ(found->awaiters[1], 12U);
  CHECK(found->awaited_truncated);
  release_on(0, error);
}

TEST_CASE("image capture: a dependent names its primary core and slot") {
  auto* primary = capture_on(1);
  auto& state = states[1];
  auto* entry = vtr::cxxabi::init_primary(
      primary, &typeid(image_error),
      +[](void* p) { static_cast<image_error*>(p)->~image_error(); });
  (void)vtr::cxxabi::add_ref(state, entry); // this fixture retains the primary
  auto* dependent = vtr::cxxabi::make_dependent(state, vtr::cxxabi::record_of(primary), nullptr);
  REQUIRE(dependent != nullptr);
  const auto slot = vtr::cxxabi::slot_of_exception(vtr::cxxabi::object_of(dependent));
  CHECK_EQ(slot.core, 1U);
  CHECK_EQ(slot.index, 0U);
  REQUIRE(vtr::cxxabi::begin_catch(state, &dependent->unwind).has_value());
  vtr::cxxabi::end_catch(state);
  CHECK_EQ(state.uncaught, 0U);
  CHECK_EQ(entry->references, 1U);
  CHECK(vtr::cxxabi::release(state, entry) == vtr::cxxabi::ref_outcome::done);
  CHECK_EQ(state.pool.in_use(), 0U);
}

TEST_CASE("image capture: foreign-core slot access and invalid platform indices panic") {
  auto* primary = capture_on(1);
  CHECK(vtr::testing::panics([&] {
    running_core = 0;
    vtr::cxxabi::exception_slot (*volatile access)(void*) noexcept = vtr::cxxabi::slot_of_exception;
    (void)access(primary);
    return;
  }));
  CHECK(vtr::testing::panics([&] {
    running_core = 2; // the configured two-core domain ends at one
    auto (*volatile read)(const std::exception&) noexcept = vtr::throw_trace::find;
    (void)read(*primary);
    return;
  }));
  release_on(1, primary);
}
