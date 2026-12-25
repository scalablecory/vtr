// Actual image capture and slot accessor over two real portable runtime pools. Only
// platform core selection and the final unwinder handoff are stand-ins; five image
// profiles independently exercise the actual ABI and unwinder.
#include <algorithm>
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
// The program's memory: what was taken, and the largest piece it still has.
std::size_t pieces = 0;
std::size_t piece_bytes = 0;
std::size_t largest_piece = SIZE_MAX;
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
extern "C" void* __wrap_vtr_exception_take(std::size_t bytes) noexcept;
extern "C" void __wrap_vtr_exception_give(void* memory, std::size_t bytes) noexcept;
extern "C" void* __real_vtr_exception_take(std::size_t bytes) noexcept {
  void* const memory = bytes <= largest_piece ? ::operator new(bytes, std::nothrow) : nullptr;
  pieces += memory != nullptr ? 1 : 0;
  piece_bytes += memory != nullptr ? bytes : 0;
  return memory;
}
extern "C" void __real_vtr_exception_give(void* memory, std::size_t bytes) noexcept {
  --pieces;
  piece_bytes -= bytes;
  ::operator delete(memory);
}
// The runtime's calls, which the linker's --wrap sends to the capture in an image.
void* vtr_exception_take(std::size_t bytes) noexcept { return __wrap_vtr_exception_take(bytes); }
void vtr_exception_give(void* memory, std::size_t bytes) noexcept {
  __wrap_vtr_exception_give(memory, bytes);
}
extern "C" [[noreturn]] void __wrap___cxa_throw(void*, std::type_info*, void (*)(void*));
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace {
image_error* allocate_on(unsigned core) {
  running_core = core;
  states[core].core = core;
  return new (__wrap___cxa_allocate_exception(sizeof(image_error))) image_error;
}
void throw_it(image_error* error) {
  void (*volatile capture)(void*, std::type_info*, void (*)(void*)) = __wrap___cxa_throw;
  try {
    capture(error, const_cast<std::type_info*>(&typeid(image_error)), nullptr);
  } catch (const handed_off&) {
  }
}
image_error* capture_on(unsigned core) {
  auto* const error = allocate_on(core);
  throw_it(error);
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
  CHECK_EQ(state.live(), 0U);
}

TEST_CASE("image capture: an exception in memory has its trace in the same piece") {
  constexpr std::size_t many = 6;
  std::array<image_error*, many> errors{};
  std::array<vtr::throw_trace::record, many> first{};
  for (std::size_t i = 0; i < many; ++i) {
    errors[i] = capture_on(0);
    const auto found = vtr::throw_trace::find(*errors[i]);
    REQUIRE(found.has_value());
    first[i] = *found;
  }
  CHECK_EQ(states[0].from_memory, many - 1);
  CHECK_EQ(pieces, many - 1);
  const auto each_has_its_own = [&](std::size_t from) {
    for (std::size_t i = from; i < many; ++i) {
      const auto found = vtr::throw_trace::find(*errors[i]);
      REQUIRE(found.has_value());
      CHECK_EQ(found->object, errors[i]);
      CHECK_EQ(found->count, first[i].count);
      CHECK(std::ranges::equal(found->frames, first[i].frames));
    }
  };
  each_has_its_own(0);
  // One from the middle of the list and the one taken last; the others stay.
  release_on(0, errors[2]);
  errors[2] = errors[1];
  first[2] = first[1];
  release_on(0, errors[5]);
  errors[5] = errors[4];
  first[5] = first[4];
  each_has_its_own(0);
  CHECK_EQ(pieces, many - 3);
  // The other core's exceptions are not this one's.
  auto* const elsewhere = capture_on(1);
  auto* const further = capture_on(1);
  CHECK(vtr::throw_trace::find(*further).has_value());
  running_core = 0;
  CHECK(!vtr::throw_trace::find(*further).has_value());
  release_on(1, further);
  release_on(1, elsewhere);
  for (const std::size_t i : {0, 1, 3, 4})
    release_on(0, errors[i]);
  CHECK_EQ(states[0].live(), 0U);
  CHECK_EQ(pieces, 0U);
  CHECK_EQ(piece_bytes, 0U);
}

// `throw outer(work())`, where `work` throws, and the handler keeps what it caught: the
// outer one's memory was taken first and its throw comes last.
TEST_CASE("image capture: one thrown while another is being made leaves both their traces") {
  auto* const in_slot = capture_on(0);
  auto* const outer = allocate_on(0);
  auto* const inner = capture_on(0);
  throw_it(outer);
  const auto of_outer = vtr::throw_trace::find(*outer);
  const auto of_inner = vtr::throw_trace::find(*inner);
  REQUIRE(of_outer.has_value());
  REQUIRE(of_inner.has_value());
  CHECK_EQ(of_outer->object, outer);
  CHECK_EQ(of_inner->object, inner);
  release_on(0, inner);
  release_on(0, outer);
  release_on(0, in_slot);
}

TEST_CASE("image capture: a chain is added to the trace of an exception in memory") {
  auto* const in_slot = capture_on(0);
  auto* const error = capture_on(0);
  const auto chain = [](void*, std::uintptr_t* out, bool&) noexcept -> std::uint8_t {
    out[0] = 31;
    return 1;
  };
  vtr::throw_trace::detail::attach_awaited(error, nullptr, chain);
  const auto found = vtr::throw_trace::find(*error);
  REQUIRE(found.has_value());
  CHECK_EQ(found->awaited, 1U);
  CHECK_EQ(found->awaiters[0], 31U);
  CHECK_EQ(vtr::throw_trace::find(*in_slot)->awaited, 0U);
  release_on(0, error);
  release_on(0, in_slot);
}

TEST_CASE("image capture: with no room for a trace too, the exception lives and is counted") {
  auto* const in_slot = capture_on(0);
  auto* const traced = capture_on(0);
  const std::uint32_t before = vtr::throw_trace::counters().dropped;
  largest_piece = sizeof(vtr::cxxabi::record) + 16;
  auto* const error = capture_on(0);
  largest_piece = SIZE_MAX;
  CHECK_EQ(states[0].from_memory, 2U);
  CHECK(!vtr::throw_trace::find(*error).has_value());
  CHECK(vtr::throw_trace::find(*traced).has_value()); // whose piece is the list's first
  CHECK_EQ(vtr::throw_trace::counters().dropped, before + 1);
  release_on(0, error);
  release_on(0, traced);
  CHECK_EQ(piece_bytes, 0U); // given back with the size it was taken with
  // Without memory at all the slots are used, traces included.
  largest_piece = 0;
  auto* const reserve = capture_on(0);
  largest_piece = SIZE_MAX;
  CHECK_EQ(states[0].pool.in_use(), 2U);
  CHECK(vtr::throw_trace::find(*reserve).has_value());
  release_on(0, reserve);
  release_on(0, in_slot);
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
