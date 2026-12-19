// One core's exception state and the operations on it (runtime.hpp).
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>

#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/runtime.hpp>

namespace vtr::cxxabi {

namespace {

// The slot index of `r`, or Capacity when `r` is not at a slot's start.
template <std::size_t Capacity>
std::size_t slot_of(const std::byte* first, const record* r) noexcept {
  const auto at = reinterpret_cast<std::uintptr_t>(r);
  const auto base = reinterpret_cast<std::uintptr_t>(first);
  if (at < base) {
    return Capacity;
  }
  const std::uintptr_t offset = at - base;
  if (offset % basic_exception_pool<Capacity>::slot_bytes != 0) {
    return Capacity;
  }
  const std::uintptr_t index = offset / basic_exception_pool<Capacity>::slot_bytes;
  return index < Capacity ? static_cast<std::size_t>(index) : Capacity;
}

} // namespace

template <std::size_t Capacity>
record* basic_exception_pool<Capacity>::take(unsigned core) noexcept {
  for (std::size_t i = 0; i < Capacity; ++i) {
    if (!used_[i]) {
      used_[i] = true;
      slots_[i] = {};
      auto* r = new (slots_[i].data()) record{};
      r->core = core;
      return r;
    }
  }
  return nullptr;
}

template <std::size_t Capacity>
void basic_exception_pool<Capacity>::put(record* entry) noexcept {
  const std::size_t i = slot_of<Capacity>(slots_[0].data(), entry);
  VTR_ASSERT(i < Capacity && used_[i]);
  used_[i] = false;
}

template <std::size_t Capacity>
bool basic_exception_pool<Capacity>::owns(const record* entry) const noexcept {
  const std::size_t i = slot_of<Capacity>(slots_[0].data(), entry);
  return i < Capacity && used_[i];
}

template <std::size_t Capacity>
std::size_t basic_exception_pool<Capacity>::index(const record* entry) const noexcept {
  const std::size_t i = slot_of<Capacity>(slots_[0].data(), entry);
  return i < Capacity && used_[i] ? i : Capacity;
}

template <std::size_t Capacity>
std::size_t basic_exception_pool<Capacity>::in_use() const noexcept {
  std::size_t n = 0;
  for (const bool u : used_) {
    n += u ? 1 : 0;
  }
  return n;
}

bool caught_stack::push(unwind::exception_header* header) noexcept {
  if (count_ == caught_depth) {
    return false;
  }
  entries_[count_++] = header;
  return true;
}

void caught_stack::pop() noexcept {
  if (count_ > 0) {
    entries_[--count_] = nullptr;
  }
}

unwind::exception_header* caught_stack::top() const noexcept {
  return count_ > 0 ? entries_[count_ - 1] : nullptr;
}

template <class State>
void* allocate_exception(State& state, std::size_t size) noexcept {
  if (size > object_capacity) {
    return nullptr;
  }
  record* r = state.pool.take(state.core);
  return r != nullptr ? object_of(r) : nullptr;
}

template <class State>
void free_exception(State& state, void* object) noexcept {
  state.pool.put(record_of(object));
}

record* init_primary(void* object, const void* type, destructor destroy) noexcept {
  record* r = record_of(object);
  r->references = 0;
  r->type = type;
  r->destroy = destroy;
  r->primary = nullptr;
  r->adjusted = object;
  r->unwind.exception_class = primary_class;
  return r;
}

template <class State>
record* make_dependent(State& state, record* primary, unwind::exception_cleanup cleanup) noexcept {
  if (primary->core != state.core) {
    return nullptr;
  }
  record* r = state.pool.take(state.core);
  if (r == nullptr) {
    return nullptr;
  }
  r->primary = primary;
  r->adjusted = object_of(primary);
  r->unwind.exception_class = dependent_class;
  r->unwind.cleanup = cleanup;
  ++primary->references;
  ++state.uncaught;
  return r;
}

template <class State>
ref_outcome add_ref(State& state, record* primary) noexcept {
  if (primary->core != state.core) {
    return ref_outcome::wrong_core;
  }
  ++primary->references;
  return ref_outcome::done;
}

template <class State>
ref_outcome release(State& state, record* primary) noexcept {
  // Mirrored default diagnostic site in src/runtime.cpp: change both release bodies.
  if (primary->core != state.core) {
    return ref_outcome::wrong_core;
  }
  VTR_ASSERT(primary->references > 0);
  if (--primary->references == 0) {
    if (primary->destroy != nullptr) {
      primary->destroy(object_of(primary));
    }
    state.pool.put(primary);
  }
  return ref_outcome::done;
}

template <class State>
unwind::exception_header* prepare_throw(State& state, void* object, const void* type,
                                        destructor destroy,
                                        unwind::exception_cleanup cleanup) noexcept {
  record* r = init_primary(object, type, destroy);
  r->references = 1;
  r->unwind.cleanup = cleanup;
  ++state.uncaught;
  return &r->unwind;
}

template <class State>
std::optional<void*> begin_catch(State& state, unwind::exception_header* header) noexcept {
  if (state.caught.top() != header && !state.caught.push(header)) {
    return std::nullopt;
  }
  if (!is_native(header)) {
    return header + 1; // a foreign exception's object follows its header
  }
  record* r = record_of(header);
  // A rethrown exception (negative count) caught again counts its old handlers too.
  r->handlers = r->handlers < 0 ? -r->handlers + 1 : r->handlers + 1;
  if (state.uncaught > 0) {
    --state.uncaught;
  }
  return r->adjusted;
}

template <class State>
void end_catch(State& state) noexcept {
  unwind::exception_header* header = state.caught.top();
  if (header == nullptr) {
    return;
  }
  if (!is_native(header)) {
    state.caught.pop();
    if (header == state.rethrown_foreign) {
      state.rethrown_foreign = nullptr; // in flight again: not deleted
      return;
    }
    if (header->cleanup != nullptr) {
      header->cleanup(unwind::reason::foreign_exception_caught, header);
    }
    return;
  }
  record* r = record_of(header);
  if (r->handlers < 0) {
    // Rethrown: the exception is in flight again; its handler's frame is being left.
    if (++r->handlers == 0) {
      state.caught.pop();
    }
    return;
  }
  if (--r->handlers > 0) {
    return;
  }
  state.caught.pop();
  if (r->primary != nullptr) {
    record* primary = r->primary;
    state.pool.put(r);
    (void)release(state, primary);
  } else {
    (void)release(state, r);
  }
}

template <class State>
unwind::exception_header* prepare_rethrow(State& state) noexcept {
  unwind::exception_header* header = state.caught.top();
  if (header == nullptr) {
    return nullptr;
  }
  if (is_native(header)) {
    record* r = record_of(header);
    r->handlers = -r->handlers;
    ++state.uncaught;
  } else {
    // A foreign exception is not counted; it leaves the stack at its handler's end.
    state.rethrown_foreign = header;
  }
  return header;
}

template <class State>
record* current(const State& state) noexcept {
  unwind::exception_header* header = state.caught.top();
  if (header == nullptr || !is_native(header)) {
    return nullptr;
  }
  return primary_of(record_of(header));
}

} // namespace vtr::cxxabi
