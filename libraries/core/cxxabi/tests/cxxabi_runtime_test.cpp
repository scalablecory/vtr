// One core's exception state (runtime.hpp): the pool and its exhaustion, the caught
// stack, handler counts through catch, rethrow and nested catches, reference counts of
// exception_ptr and dependent exceptions, foreign exceptions, and the core check. The
// cases follow what compiled code calls in each situation (Itanium C++ ABI, 2.4 and
// 2.5): __cxa_allocate_exception, __cxa_throw, __cxa_begin_catch, __cxa_end_catch,
// __cxa_rethrow, std::current_exception and std::rethrow_exception.
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vtr/cxxabi/runtime.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::cxxabi;
using vtr::unwind::exception_header;
using vtr::unwind::reason;

namespace {

int destroyed = 0;
void count_destroy(void* /*object*/) { ++destroyed; }
void no_cleanup(reason /*why*/, exception_header* /*header*/) noexcept {}
const int type_tag = 0; // stands in for a std::type_info

// A thrown object: allocated, constructed (here: written) and prepared for the raise.
exception_header* throw_one(core_state& state, std::uint32_t value = 7) {
  void* object = allocate_exception(state, sizeof(value));
  REQUIRE(object != nullptr);
  *static_cast<std::uint32_t*>(object) = value;
  return prepare_throw(state, object, &type_tag, &count_destroy, &no_cleanup);
}

int foreign_deleted = 0;
void delete_foreign(reason why, exception_header* /*header*/) noexcept {
  foreign_deleted += why == reason::foreign_exception_caught ? 1 : 100;
}

template <class State>
void check_slot_indices() {
  State state;
  record* entries[5]{};
  const std::size_t capacity = state.pool.capacity;
  for (std::size_t i = 0; i < capacity; ++i) {
    void* object = allocate_exception(state, 1);
    REQUIRE(object != nullptr);
    entries[i] = record_of(object);
    CHECK_EQ(state.pool.index(entries[i]), i);
  }
  state.pool.put(entries[1]);
  CHECK_EQ(state.pool.index(entries[1]), capacity);
  const auto* interior =
      reinterpret_cast<const record*>(reinterpret_cast<const std::byte*>(entries[0]) + 1);
  CHECK_EQ(state.pool.index(interior), capacity);
  State other;
  void* foreign = allocate_exception(other, 1);
  CHECK_EQ(state.pool.index(record_of(foreign)), capacity);
  free_exception(other, foreign);
  void* reused = allocate_exception(state, 1);
  REQUIRE(reused != nullptr);
  CHECK_EQ(record_of(reused), entries[1]);
  CHECK_EQ(state.pool.index(record_of(reused)), 1U);
  for (std::size_t i = 0; i < capacity; ++i)
    state.pool.put(entries[i]);
}

} // namespace

TEST_CASE("pool: four slots per core, then refused; an oversized object is refused") {
  core_state state;
  void* objects[4]{};
  for (auto& o : objects) {
    o = allocate_exception(state, 64); // object_capacity, as a literal
    REQUIRE(o != nullptr);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(o) % 16, 0U);
  }
  CHECK_EQ(state.pool.in_use(), 4U);
  CHECK(allocate_exception(state, 1) == nullptr);
  free_exception(state, objects[2]);
  CHECK_EQ(state.pool.in_use(), 3U);
  void* again = allocate_exception(state, 8);
  CHECK(again == objects[2]);
  free_exception(state, again);
  CHECK(allocate_exception(state, 65) == nullptr);
  CHECK_EQ(state.pool.in_use(), 3U);
}

TEST_CASE("pool: explicit five-slot storage preserves exhaustion and core-local release") {
  static_assert(sizeof(core_state) == sizeof(basic_core_state<4>));
  static_assert(sizeof(exception_pool) == sizeof(basic_exception_pool<4>));
  basic_core_state<5> state;
  state.core = 2;
  void* objects[5]{};
  destroyed = 0;
  for (auto& object : objects) {
    object = allocate_exception(state, 64);
    REQUIRE(object != nullptr);
    auto* entry = init_primary(object, &type_tag, &count_destroy);
    CHECK(add_ref(state, entry) == ref_outcome::done);
  }
  CHECK_EQ(state.pool.in_use(), 5U);
  CHECK(allocate_exception(state, 1) == nullptr);
  CHECK(allocate_exception(state, 65) == nullptr);
  basic_core_state<5> other;
  CHECK(release(other, record_of(objects[0])) == ref_outcome::wrong_core);
  CHECK_EQ(destroyed, 0);
  for (auto* object : objects)
    CHECK(release(state, record_of(object)) == ref_outcome::done);
  CHECK_EQ(destroyed, 5);
  CHECK_EQ(state.pool.in_use(), 0U);
  void* reused = allocate_exception(state, 1);
  CHECK(reused == objects[0]);
  free_exception(state, reused);
}

TEST_CASE("pool: slot indices reject freed interior and foreign entries at both capacities") {
  check_slot_indices<core_state>();
  check_slot_indices<basic_core_state<5>>();
}

TEST_CASE("pool: a slot is zeroed when taken, and records its core") {
  core_state state;
  state.core = 3;
  void* object = allocate_exception(state, 8);
  record* r = record_of(object);
  r->handlers = 5;
  r->references = 9;
  free_exception(state, object);
  void* again = allocate_exception(state, 8);
  REQUIRE(again == object);
  CHECK_EQ(record_of(again)->handlers, 0);
  CHECK_EQ(record_of(again)->references, 0U);
  CHECK_EQ(record_of(again)->core, 3U);
  CHECK(state.pool.owns(record_of(again)));
  CHECK(!state.pool.owns(record_of(again) + 1));
}

TEST_CASE("throw and catch: one handler, the object destroyed at its end") {
  core_state state;
  destroyed = 0;
  exception_header* header = throw_one(state, 42);
  CHECK_EQ(header->exception_class, primary_class);
  CHECK_EQ(state.uncaught, 1U);
  record* r = record_of(header);
  CHECK_EQ(r->references, 1U);
  const std::optional<void*> caught = begin_catch(state, header);
  REQUIRE(caught.has_value());
  CHECK_EQ(*static_cast<std::uint32_t*>(*caught), 42U);
  CHECK_EQ(state.uncaught, 0U);
  CHECK(current(state) == r);
  end_catch(state);
  CHECK_EQ(destroyed, 1);
  CHECK_EQ(state.pool.in_use(), 0U);
  CHECK(state.caught.top() == nullptr);
  CHECK(current(state) == nullptr);
  end_catch(state); // nothing caught: nothing happens
  CHECK_EQ(destroyed, 1);
}

TEST_CASE("nested: an exception caught inside another's handler ends first") {
  core_state state;
  destroyed = 0;
  exception_header* outer = throw_one(state, 1);
  (void)begin_catch(state, outer);
  exception_header* inner = throw_one(state, 2);
  CHECK_EQ(state.pool.in_use(), 2U);
  CHECK(*static_cast<std::uint32_t*>(*begin_catch(state, inner)) == 2U);
  CHECK_EQ(state.caught.size(), 2U);
  CHECK(current(state) == record_of(inner));
  end_catch(state);
  CHECK_EQ(destroyed, 1);
  CHECK(current(state) == record_of(outer));
  end_catch(state);
  CHECK_EQ(destroyed, 2);
  CHECK_EQ(state.pool.in_use(), 0U);
}

TEST_CASE("rethrow: the exception stays caught until its handler's frame is left") {
  core_state state;
  destroyed = 0;
  exception_header* header = throw_one(state);
  (void)begin_catch(state, header);
  record* r = record_of(header);
  CHECK(prepare_rethrow(state) == header);
  CHECK_EQ(r->handlers, -1);
  CHECK_EQ(state.uncaught, 1U);
  // Caught again in an outer frame: the rethrowing handler's cleanup ran first and
  // ended its catch, which takes it off the stack without destroying it.
  end_catch(state);
  CHECK_EQ(r->handlers, 0);
  CHECK(state.caught.top() == nullptr);
  CHECK_EQ(destroyed, 0);
  (void)begin_catch(state, header);
  CHECK_EQ(r->handlers, 1);
  CHECK_EQ(state.uncaught, 0U);
  end_catch(state);
  CHECK_EQ(destroyed, 1);
}

TEST_CASE("rethrow: caught again inside the same handler counts both handlers") {
  core_state state;
  destroyed = 0;
  exception_header* header = throw_one(state);
  (void)begin_catch(state, header);
  CHECK(prepare_rethrow(state) == header);
  // try { throw; } catch (...) {} inside the handler: no frame of it is left.
  (void)begin_catch(state, header);
  record* r = record_of(header);
  CHECK_EQ(r->handlers, 2);
  CHECK_EQ(state.caught.size(), 1U);
  end_catch(state);
  CHECK_EQ(destroyed, 0);
  end_catch(state);
  CHECK_EQ(destroyed, 1);
  CHECK(prepare_rethrow(state) == nullptr); // nothing caught: the caller terminates
}

TEST_CASE("exception_ptr: a captured exception outlives its handler") {
  core_state state;
  destroyed = 0;
  exception_header* header = throw_one(state, 9);
  (void)begin_catch(state, header);
  record* captured = current(state);
  REQUIRE(captured != nullptr);
  CHECK(add_ref(state, captured) == ref_outcome::done); // exception_ptr(void*)
  end_catch(state);
  CHECK_EQ(destroyed, 0);
  CHECK_EQ(captured->references, 1U);
  // std::rethrow_exception: a dependent record throws the same object.
  record* dependent = make_dependent(state, captured, &no_cleanup);
  REQUIRE(dependent != nullptr);
  CHECK_EQ(dependent->unwind.exception_class, dependent_class);
  CHECK_EQ(captured->references, 2U);
  CHECK_EQ(state.uncaught, 1U);
  CHECK_EQ(state.pool.in_use(), 2U);
  const std::optional<void*> object = begin_catch(state, &dependent->unwind);
  CHECK(object == object_of(captured));
  CHECK(current(state) == captured);
  end_catch(state);
  CHECK_EQ(state.pool.in_use(), 1U); // the dependent's slot back
  CHECK_EQ(destroyed, 0);
  CHECK(release(state, captured) == ref_outcome::done); // the last exception_ptr
  CHECK_EQ(destroyed, 1);
  CHECK_EQ(state.pool.in_use(), 0U);
}

TEST_CASE("exception_ptr: make_exception_ptr's record starts with no reference") {
  core_state state;
  destroyed = 0;
  void* object = allocate_exception(state, 4);
  record* r = init_primary(object, &type_tag, &count_destroy);
  CHECK_EQ(r->references, 0U);
  CHECK(r->adjusted == object);
  CHECK(add_ref(state, r) == ref_outcome::done);
  CHECK(release(state, r) == ref_outcome::done);
  CHECK_EQ(destroyed, 1);
  CHECK_EQ(state.pool.in_use(), 0U);
}

TEST_CASE("exception_ptr: a record of another core is refused, not counted") {
  core_state home;
  core_state other;
  other.core = 1;
  void* object = allocate_exception(home, 4);
  record* r = init_primary(object, &type_tag, nullptr);
  CHECK(add_ref(other, r) == ref_outcome::wrong_core);
  CHECK(release(other, r) == ref_outcome::wrong_core);
  CHECK(make_dependent(other, r, &no_cleanup) == nullptr);
  CHECK_EQ(r->references, 0U);
  CHECK_EQ(other.pool.in_use(), 0U);
}

TEST_CASE("exception_ptr: a rethrow with the pool full is refused, the primary unchanged") {
  core_state state;
  void* objects[4]{};
  for (auto& o : objects) {
    o = allocate_exception(state, 4);
  }
  record* r = init_primary(objects[0], &type_tag, nullptr);
  CHECK(make_dependent(state, r, &no_cleanup) == nullptr);
  CHECK_EQ(r->references, 0U);
  CHECK_EQ(state.uncaught, 0U);
}

TEST_CASE("foreign: caught, then deleted through its cleanup at the handler's end") {
  core_state state;
  foreign_deleted = 0;
  exception_header foreign{.exception_class = 0x1234, .cleanup = &delete_foreign};
  const std::optional<void*> object = begin_catch(state, &foreign);
  CHECK(object == &foreign + 1);
  CHECK(current(state) == nullptr); // not a C++ exception
  end_catch(state);
  CHECK_EQ(foreign_deleted, 1);
  CHECK(state.caught.top() == nullptr);
}

TEST_CASE("foreign: rethrown, it leaves at its handler's end undeleted, and the outer stays") {
  core_state state;
  foreign_deleted = 0;
  int object = 0;
  exception_header* outer =
      prepare_throw(state, allocate_exception(state, sizeof(object)), &object, nullptr, nullptr);
  (void)begin_catch(state, outer);
  exception_header foreign{.exception_class = 0x1234, .cleanup = &delete_foreign};
  (void)begin_catch(state, &foreign);
  CHECK(prepare_rethrow(state) == &foreign);
  CHECK(state.caught.top() == &foreign); // until the handler's end
  end_catch(state);                      // the rethrowing handler's frame is left
  CHECK_EQ(foreign_deleted, 0);
  CHECK(state.caught.top() == outer); // the outer handler's exception is still caught
  CHECK(state.rethrown_foreign == nullptr);
  // Caught again further up, it is deleted at that handler's end.
  (void)begin_catch(state, &foreign);
  end_catch(state);
  CHECK_EQ(foreign_deleted, 1);
  CHECK(state.caught.top() == outer);
  end_catch(state);
  CHECK_EQ(state.pool.in_use(), 0U);
}

TEST_CASE("caught stack: refused past its depth") {
  core_state state;
  exception_header foreign[9]{};
  for (std::size_t i = 0; i < 8; ++i) { // caught_depth, as a literal
    foreign[i].exception_class = 0x1234;
    CHECK(begin_catch(state, &foreign[i]).has_value());
  }
  foreign[8].exception_class = 0x1234;
  CHECK(!begin_catch(state, &foreign[8]).has_value());
  CHECK_EQ(state.caught.size(), 8U);
}

TEST_CASE("a handler's null object (a thrown null pointer) is caught, not refused") {
  core_state state;
  exception_header* header = throw_one(state);
  record_of(header)->adjusted = nullptr; // what a pointer clause leaves for a null pointer
  const std::optional<void*> caught = begin_catch(state, header);
  REQUIRE(caught.has_value());
  CHECK(*caught == nullptr);
  CHECK_EQ(state.caught.size(), 1U);
  end_catch(state);
  CHECK_EQ(state.pool.in_use(), 0U);
}
