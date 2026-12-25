// One core's exceptions (runtime.hpp): where records come from, the caught list, and the
// operations.
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>

#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/runtime.hpp>

namespace vtr::cxxabi {

// ---- The slots

record* exception_pool::take(unsigned core, std::size_t first) noexcept {
  for (std::size_t i = 0; i < first; ++i) {
    if (!used_[i]) {
      used_[i] = true;
      auto* r = new (slots_[i].data()) record{};
      r->core = core;
      return r;
    }
  }
  return nullptr;
}

void exception_pool::put(record* entry) noexcept {
  const std::size_t i = index(entry);
  VTR_ASSERT(i < capacity);
  used_[i] = false;
}

std::size_t exception_pool::index(const record* entry) const noexcept {
  for (std::size_t i = 0; i < capacity; ++i) {
    if (static_cast<const void*>(slots_[i].data()) == entry) {
      return used_[i] ? i : capacity;
    }
  }
  return capacity;
}

std::size_t exception_pool::in_use() const noexcept {
  std::size_t n = 0;
  for (const bool u : used_) {
    n += u ? 1 : 0;
  }
  return n;
}

// ---- The caught list

void caught_list::push(record* entry) noexcept {
  entry->below = top_;
  top_ = entry;
}

void caught_list::pop() noexcept {
  if (top_ != nullptr) {
    top_ = top_->below;
  }
}

std::size_t caught_list::size() const noexcept {
  std::size_t n = 0;
  for (const record* r = top_; r != nullptr; r = r->below) {
    ++n;
  }
  return n;
}

// ---- The operations

namespace {

// A record and room for an object of `size` bytes after it; null when there is none.
record* take(core_state& state, std::size_t size) noexcept {
  const bool fits = size <= object_capacity;
  if (fits) {
    if (record* const r = state.pool.take(state.core, slots_before_memory); r != nullptr) {
      return r;
    }
  }
  constexpr std::size_t largest = SIZE_MAX - sizeof(record) - (alignof(record) - 1);
  if (size <= largest) {
    const std::size_t bytes =
        sizeof(record) + (size + alignof(record) - 1) / alignof(record) * alignof(record);
    if (void* const memory = vtr_exception_take(bytes); memory != nullptr) {
      auto* r = new (memory) record{};
      r->bytes = bytes;
      r->core = state.core;
      ++state.from_memory;
      return r;
    }
  }
  return fits ? state.pool.take(state.core) : nullptr;
}

void put(core_state& state, record* entry) noexcept {
  if (entry->bytes == 0) {
    state.pool.put(entry);
    return;
  }
  --state.from_memory;
  vtr_exception_give(entry, entry->bytes);
}

unwind::exception_header* header_of(record* entry) noexcept {
  // A foreign exception's object follows its header, as `adjusted` keeps it.
  return is_native(&entry->unwind) ? &entry->unwind
                                   : static_cast<unwind::exception_header*>(entry->adjusted) - 1;
}

} // namespace

void* allocate_exception(core_state& state, std::size_t size) noexcept {
  record* r = take(state, size);
  return r != nullptr ? object_of(r) : nullptr;
}

void free_exception(core_state& state, void* object) noexcept { put(state, record_of(object)); }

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

record* make_dependent(core_state& state, record* primary,
                       unwind::exception_cleanup cleanup) noexcept {
  if (primary->core != state.core) {
    return nullptr;
  }
  record* r = take(state, 0);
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

ref_outcome add_ref(core_state& state, record* primary) noexcept {
  if (primary->core != state.core) {
    return ref_outcome::wrong_core;
  }
  ++primary->references;
  return ref_outcome::done;
}

ref_outcome release(core_state& state, record* primary) noexcept {
  if (primary->core != state.core) {
    return ref_outcome::wrong_core;
  }
  VTR_ASSERT(primary->references > 0);
  if (--primary->references == 0) {
    if (primary->destroy != nullptr) {
      primary->destroy(object_of(primary));
    }
    put(state, primary);
  }
  return ref_outcome::done;
}

ref_outcome release_caught(core_state& state, record* entry) noexcept {
  record* const primary = primary_of(entry);
  if (primary != entry) {
    put(state, entry);
  }
  return release(state, primary);
}

unwind::exception_header* prepare_throw(core_state& state, void* object, const void* type,
                                        destructor destroy,
                                        unwind::exception_cleanup cleanup) noexcept {
  record* r = init_primary(object, type, destroy);
  r->references = 1;
  r->unwind.cleanup = cleanup;
  ++state.uncaught;
  return &r->unwind;
}

std::optional<void*> begin_catch(core_state& state, unwind::exception_header* header) noexcept {
  // One that is on top already was caught by a handler around this one.
  if (!is_native(header)) {
    if (innermost(state) != header) {
      record* r = take(state, 0);
      if (r == nullptr) {
        return std::nullopt;
      }
      r->adjusted = header + 1;
      state.caught.push(r);
    }
    return header + 1;
  }
  record* r = record_of(header);
  if (state.caught.top() != r) {
    state.caught.push(r);
  }
  // A rethrown exception (negative count) caught again counts its old handlers too.
  r->handlers = r->handlers < 0 ? -r->handlers + 1 : r->handlers + 1;
  if (state.uncaught > 0) {
    --state.uncaught;
  }
  return r->adjusted;
}

void end_catch(core_state& state) noexcept {
  record* const r = state.caught.top();
  if (r == nullptr) {
    return;
  }
  if (!is_native(&r->unwind)) {
    unwind::exception_header* const header = header_of(r);
    state.caught.pop();
    put(state, r);
    if (header == state.rethrown_foreign) {
      state.rethrown_foreign = nullptr; // in flight again: not deleted
      return;
    }
    if (header->cleanup != nullptr) {
      header->cleanup(unwind::reason::foreign_exception_caught, header);
    }
    return;
  }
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
  (void)release_caught(state, r);
}

unwind::exception_header* prepare_rethrow(core_state& state) noexcept {
  unwind::exception_header* const header = innermost(state);
  if (header == nullptr) {
    return nullptr;
  }
  if (is_native(header)) {
    record* r = record_of(header);
    r->handlers = -r->handlers;
    ++state.uncaught;
  } else {
    // A foreign exception is not counted; it leaves the list at its handler's end.
    state.rethrown_foreign = header;
  }
  return header;
}

unwind::exception_header* innermost(const core_state& state) noexcept {
  record* const r = state.caught.top();
  return r != nullptr ? header_of(r) : nullptr;
}

record* current(const core_state& state) noexcept {
  record* const r = state.caught.top();
  return r != nullptr && is_native(&r->unwind) ? primary_of(r) : nullptr;
}

} // namespace vtr::cxxabi
