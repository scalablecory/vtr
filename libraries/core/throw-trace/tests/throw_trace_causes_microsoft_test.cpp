// cause_of where the C++ runtime lays out a std::exception_ptr or its record in another way
// than src/causes_microsoft.cpp reads (a vcruntime newer than the build): the cause is there
// and not named, and the program goes on. Each case changes one word of a real nest and puts
// it back.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/causes.hpp>

namespace trace = vtr::throw_trace;

namespace {

// Its std::exception is not at its start, so that an object at address 0 would give another.
struct tagged {
  virtual ~tagged() = default;
};
struct inner_failure : tagged, std::exception {};
struct outer_failure : std::exception {};

[[gnu::noinline]] void nest() {
  try {
    throw inner_failure{};
  } catch (const inner_failure&) {
    std::throw_with_nested(outer_failure{});
  }
}
void (*volatile nest_fn)() = nest;

// The nest's own std::exception_ptr, which lies after std::nested_exception's virtual table
// pointer.
std::byte* pointer_of(std::exception& outer) {
  return reinterpret_cast<std::byte*>(dynamic_cast<std::nested_exception*>(&outer)) + sizeof(void*);
}

std::byte* record_of(std::exception& outer) {
  std::byte* record;
  std::memcpy(&record, pointer_of(outer), sizeof record);
  return record;
}

bool named(const std::exception& outer) {
  const trace::cause c = trace::cause_of(outer);
  CHECK(c.nested);
  return c.exception != nullptr;
}

// Whether the cause is named while the word at `at` holds `value`.
template <class T>
bool named_with(const std::exception& outer, std::byte* at, T value) {
  T before;
  std::memcpy(&before, at, sizeof before);
  std::memcpy(at, &value, sizeof value);
  const bool is_named = named(outer);
  std::memcpy(at, &before, sizeof before);
  return is_named;
}

} // namespace

TEST_CASE("throw-trace causes: a record that is no C++ throw's gives a cause without a name") {
  bool caught = false;
  try {
    nest_fn();
  } catch (std::exception& outer) {
    caught = true;
    std::byte* const record = record_of(outer);
    CHECK(named(outer));
    CHECK(!named_with(outer, record, std::uint32_t{0xC0000005})); // the code
    CHECK(!named_with(outer, record + 24, std::uint32_t{3}));     // the parameters' count
    CHECK(!named_with(outer, record + 32, std::uint32_t{0}));     // the magic number
    CHECK(!named_with(outer, record + 40, std::uintptr_t{0}));    // the object
    CHECK(!named_with(outer, record + 48, std::uintptr_t{0}));    // the throw's description
    CHECK(!named_with(outer, record + 56, std::uintptr_t{0}));    // the image
    CHECK(named(outer));
  }
  CHECK(caught);
}

TEST_CASE("throw-trace causes: an exception_ptr whose words are not a record after its count "
          "is not followed") {
  bool caught = false;
  try {
    nest_fn();
  } catch (std::exception& outer) {
    caught = true;
    // A whole record at another place: only the comparison of the two words refuses it.
    alignas(8) std::array<std::byte, 64> elsewhere;
    std::memcpy(elsewhere.data(), record_of(outer), sizeof elsewhere);
    CHECK(!named_with(outer, pointer_of(outer), elsewhere.data()));
    CHECK(!named_with(outer, pointer_of(outer), std::uintptr_t{1}));
    CHECK(named(outer));
  }
  CHECK(caught);
}
