// One core's exception state (runtime.hpp): where records come from (a slot, the program's memory,
// a slot again without memory), the caught list, handler counts through catch, rethrow and nested
// catches, reference counts of exception_ptr and dependent exceptions, foreign exceptions, the core
// check, and the text of an uncaught one. The cases follow what compiled code calls in each
// situation (Itanium C++ ABI, 2.4 and 2.5): __cxa_allocate_exception, __cxa_throw,
// __cxa_begin_catch, __cxa_end_catch, __cxa_rethrow, std::current_exception and
// std::rethrow_exception.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <string_view>

#include <vtr/cxxabi/runtime.hpp>
#include <vtr/cxxabi/uncaught.hpp>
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

// The program's memory, as an image's heap would give it: pieces counted, filled with what
// must not be read as a record, refused when a case says that there is none.
bool memory_left = true;
std::size_t pieces = 0;
std::size_t piece_bytes = 0;

struct without_memory {
  without_memory() { memory_left = false; }
  without_memory(const without_memory&) = delete;
  without_memory& operator=(const without_memory&) = delete;
  ~without_memory() { memory_left = true; }
};

// Every slot taken and no memory left: nothing more can be thrown.
struct nothing_free {
  without_memory none;
  core_state* state;
  std::array<void*, slots_per_core> objects{};
  explicit nothing_free(core_state& s) : state(&s) {
    for (void*& o : objects)
      if (state->pool.in_use() < slots_per_core)
        o = allocate_exception(*state, 1);
  }
  nothing_free(const nothing_free&) = delete;
  nothing_free& operator=(const nothing_free&) = delete;
  ~nothing_free() {
    for (void* o : objects)
      if (o != nullptr)
        free_exception(*state, o);
  }
};

} // namespace

void* vtr_exception_take(std::size_t bytes) noexcept {
  void* const memory = memory_left ? ::operator new(bytes, std::nothrow) : nullptr;
  if (memory == nullptr)
    return nullptr;
  std::memset(memory, 0xa5, bytes);
  ++pieces;
  piece_bytes += bytes;
  return memory;
}

void vtr_exception_give(void* memory, std::size_t bytes) noexcept {
  --pieces;
  piece_bytes -= bytes;
  ::operator delete(memory);
}

TEST_CASE("memory: the first exception lies in a slot, every further one in memory") {
  core_state state;
  std::array<void*, 20> objects{};
  for (void*& o : objects) {
    o = allocate_exception(state, 64); // object_capacity, as a literal
    REQUIRE(o != nullptr);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(o) % 16, 0U);
  }
  CHECK_EQ(state.pool.in_use(), 1U);
  CHECK_EQ(state.pool.index(record_of(objects[0])), 0U);
  CHECK_EQ(state.from_memory, 19U);
  CHECK_EQ(state.live(), 20U);
  CHECK_EQ(pieces, 19U);
  // The slot is free again: the next exception takes it, although others are held.
  free_exception(state, objects[0]);
  objects[0] = allocate_exception(state, 1);
  CHECK_EQ(state.pool.in_use(), 1U);
  CHECK_EQ(pieces, 19U);
  for (void* o : objects)
    free_exception(state, o);
  CHECK_EQ(state.live(), 0U);
  CHECK_EQ(pieces, 0U);
  CHECK_EQ(piece_bytes, 0U); // each given back with the size it was taken with
}

TEST_CASE("memory: an object larger than a slot has room for every byte, aligned") {
  core_state state;
  for (const std::size_t size : {std::size_t{65}, std::size_t{80}, std::size_t{5000}}) {
    void* const object = allocate_exception(state, size);
    REQUIRE(object != nullptr);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(object) % 16, 0U);
    CHECK_EQ(state.pool.in_use(), 0U);
    CHECK(piece_bytes >= sizeof(record) + size);
    CHECK_EQ(piece_bytes % 16, 0U);
    std::memset(object, 0x5a, size);
    free_exception(state, object);
    CHECK_EQ(piece_bytes, 0U);
  }
  CHECK(allocate_exception(state, SIZE_MAX) == nullptr); // no size that wraps
  CHECK(allocate_exception(state, SIZE_MAX - sizeof(record)) == nullptr);
  CHECK_EQ(state.live(), 0U);
}

TEST_CASE("memory: with none left the slots are used, and refused only when all are taken") {
  core_state state;
  void* const held = allocate_exception(state, 8);
  void* const in_memory = allocate_exception(state, 8);
  const without_memory none;
  CHECK(allocate_exception(state, 65) == nullptr); // no slot holds it
  std::array<void*, 3> objects{};
  for (void*& o : objects) {
    o = allocate_exception(state, 64);
    REQUIRE(o != nullptr);
  }
  CHECK_EQ(state.pool.in_use(), 4U);
  CHECK(allocate_exception(state, 1) == nullptr);
  free_exception(state, objects[1]);
  CHECK(allocate_exception(state, 1) == objects[1]);
  // What came from memory goes back there, not to a slot.
  free_exception(state, in_memory);
  CHECK_EQ(state.pool.in_use(), 4U);
  CHECK_EQ(pieces, 0U);
  for (void* o : objects)
    free_exception(state, o);
  free_exception(state, held);
  CHECK_EQ(state.live(), 0U);
}

TEST_CASE("pool: slot indices reject freed, interior and other pools' records") {
  exception_pool pool;
  std::array<record*, slots_per_core> entries{};
  for (std::size_t i = 0; i < slots_per_core; ++i) {
    entries[i] = pool.take(0);
    REQUIRE(entries[i] != nullptr);
    CHECK_EQ(pool.index(entries[i]), i);
  }
  CHECK(pool.take(0) == nullptr);
  pool.put(entries[1]);
  CHECK_EQ(pool.index(entries[1]), slots_per_core);
  const auto* interior =
      reinterpret_cast<const record*>(reinterpret_cast<const std::byte*>(entries[0]) + 1);
  CHECK_EQ(pool.index(interior), slots_per_core);
  exception_pool other;
  CHECK_EQ(pool.index(other.take(0)), slots_per_core);
  CHECK(pool.take(0) == entries[1]);
  CHECK_EQ(pool.index(entries[1]), 1U);
}

TEST_CASE("a record is zeroed when taken, in a slot and in memory, and knows its core") {
  core_state state;
  state.core = 3;
  void* const first = allocate_exception(state, 8);
  record_of(first)->handlers = 5;
  record_of(first)->references = 9;
  free_exception(state, first);
  void* const slot = allocate_exception(state, 8);
  REQUIRE(slot == first);
  void* const memory = allocate_exception(state, 8);
  for (void* const object : {slot, memory}) {
    const record& r = *record_of(object);
    CHECK_EQ(r.handlers, 0);
    CHECK_EQ(r.references, 0U);
    CHECK(r.primary == nullptr);
    CHECK_EQ(r.unwind.exception_class, 0U);
    CHECK_EQ(r.core, 3U);
    free_exception(state, object);
  }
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
  CHECK_EQ(state.live(), 0U);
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
  CHECK_EQ(state.live(), 2U);
  CHECK(*static_cast<std::uint32_t*>(*begin_catch(state, inner)) == 2U);
  CHECK_EQ(state.caught.size(), 2U);
  CHECK(current(state) == record_of(inner));
  end_catch(state);
  CHECK_EQ(destroyed, 1);
  CHECK(current(state) == record_of(outer));
  end_catch(state);
  CHECK_EQ(destroyed, 2);
  CHECK_EQ(state.live(), 0U);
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
  // ended its catch, which takes it off the list without destroying it.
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
  CHECK_EQ(state.live(), 2U);
  const std::optional<void*> object = begin_catch(state, &dependent->unwind);
  CHECK(object == object_of(captured));
  CHECK(current(state) == captured);
  end_catch(state);
  CHECK_EQ(state.live(), 1U); // the dependent's record back
  CHECK_EQ(destroyed, 0);
  CHECK(release(state, captured) == ref_outcome::done); // the last exception_ptr
  CHECK_EQ(destroyed, 1);
  CHECK_EQ(state.live(), 0U);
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
  CHECK_EQ(state.live(), 0U);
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
  CHECK_EQ(other.live(), 0U);
}

TEST_CASE("exception_ptr: a rethrow finds memory, a slot without it, then is refused") {
  core_state state;
  record* const r = init_primary(allocate_exception(state, 4), &type_tag, nullptr);
  record* const in_memory = make_dependent(state, r, &no_cleanup);
  REQUIRE(in_memory != nullptr);
  CHECK_EQ(state.from_memory, 1U);
  {
    const without_memory none;
    record* const in_slot = make_dependent(state, r, &no_cleanup);
    REQUIRE(in_slot != nullptr);
    CHECK_EQ(state.pool.in_use(), 2U);
    (void)begin_catch(state, &in_slot->unwind);
    end_catch(state);
  }
  {
    const nothing_free full(state);
    CHECK(make_dependent(state, r, &no_cleanup) == nullptr);
  }
  CHECK_EQ(r->references, 1U); // the primary unchanged by the refusal
  CHECK_EQ(state.uncaught, 1U);
  (void)begin_catch(state, &in_memory->unwind);
  end_catch(state); // and with it the primary's last reference
  CHECK_EQ(state.live(), 0U);
  CHECK_EQ(pieces, 0U);
}

TEST_CASE("another runtime's end of a dependent gives back it and its primary's reference") {
  core_state state;
  destroyed = 0;
  record* const r = init_primary(allocate_exception(state, 4), &type_tag, &count_destroy);
  CHECK(add_ref(state, r) == ref_outcome::done);
  record* const dependent = make_dependent(state, r, &no_cleanup);
  REQUIRE(dependent != nullptr);
  CHECK(release_caught(state, dependent) == ref_outcome::done);
  CHECK_EQ(state.live(), 1U);
  CHECK_EQ(destroyed, 0);
  CHECK(release_caught(state, r) == ref_outcome::done);
  CHECK_EQ(state.live(), 0U);
  CHECK_EQ(destroyed, 1);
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
  CHECK(innermost(state) == &foreign); // until the handler's end
  end_catch(state);                    // the rethrowing handler's frame is left
  CHECK_EQ(foreign_deleted, 0);
  CHECK(innermost(state) == outer); // the outer handler's exception is still caught
  CHECK(state.rethrown_foreign == nullptr);
  // Caught again further up, it is deleted at that handler's end.
  (void)begin_catch(state, &foreign);
  end_catch(state);
  CHECK_EQ(foreign_deleted, 1);
  CHECK(innermost(state) == outer);
  end_catch(state);
  CHECK_EQ(state.live(), 0U);
}

TEST_CASE("foreign: caught again inside the handler that rethrew it, it has one record") {
  core_state state;
  exception_header foreign{.exception_class = 0x1234, .cleanup = &delete_foreign};
  (void)begin_catch(state, &foreign);
  CHECK(prepare_rethrow(state) == &foreign);
  CHECK(begin_catch(state, &foreign) == &foreign + 1);
  CHECK_EQ(state.caught.size(), 1U);
  CHECK_EQ(state.live(), 1U);
}

TEST_CASE("foreign: with neither memory nor a slot for its place in the list, refused") {
  core_state state;
  foreign_deleted = 0;
  exception_header foreign{.exception_class = 0x1234, .cleanup = &delete_foreign};
  {
    const nothing_free full(state);
    CHECK(!begin_catch(state, &foreign).has_value());
    CHECK_EQ(state.caught.size(), 0U);
  }
  CHECK(begin_catch(state, &foreign).has_value());
  CHECK_EQ(state.live(), 1U);
  end_catch(state);
  CHECK_EQ(foreign_deleted, 1);
  CHECK_EQ(state.live(), 0U);
}

TEST_CASE("caught list: fifty handlers inside each other, native and foreign, end in order") {
  core_state state;
  destroyed = 0;
  foreign_deleted = 0;
  std::array<exception_header, 25> foreign{};
  std::array<exception_header*, 50> caught{};
  for (std::size_t i = 0; i < caught.size(); ++i) {
    if (i % 2 == 0) {
      caught[i] = throw_one(state);
    } else {
      foreign[i / 2].exception_class = 0x1234;
      foreign[i / 2].cleanup = &delete_foreign;
      caught[i] = &foreign[i / 2];
    }
    CHECK(begin_catch(state, caught[i]).has_value());
  }
  CHECK_EQ(state.caught.size(), 50U);
  for (std::size_t i = caught.size(); i-- > 0;) {
    CHECK(innermost(state) == caught[i]);
    end_catch(state);
  }
  CHECK(innermost(state) == nullptr);
  CHECK_EQ(destroyed, 25);
  CHECK_EQ(foreign_deleted, 25);
  CHECK_EQ(state.live(), 0U);
  CHECK_EQ(pieces, 0U);
}

std::array<char, 32> console{};
std::size_t console_size = 0;
void to_console(char c) noexcept {
  if (console_size < console.size())
    console[console_size++] = c;
}

TEST_CASE("an uncaught exception's text is one line, each control character a question mark") {
  console_size = 0;
  put("no\n\x1b[2Jw\xc3\xa4ter", to_console);
  CHECK(std::string_view(console.data(), console_size) == "no??[2Jw\xc3\xa4ter");
  put(nullptr, to_console); // a what() may return null
  put("", to_console);
  CHECK_EQ(console_size, std::strlen("no??[2Jw\xc3\xa4ter"));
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
  CHECK_EQ(state.live(), 0U);
}
