// The runtime's default diagnostic sites and explicitly instantiated typed operations.
#include <vtr/cxxabi/detail/runtime_impl.hpp>

namespace vtr::cxxabi {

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

void exception_pool::put(record* entry) noexcept {
  const std::size_t i = slot_of<slots_per_core>(slots_[0].data(), entry);
  VTR_ASSERT(i < slots_per_core && used_[i]);
  used_[i] = false;
}

ref_outcome release(core_state& state, record* primary) noexcept {
  // Mirrored in detail/runtime_impl.hpp: change both release bodies.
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
template class basic_exception_pool<4>;
template void* allocate_exception(core_state& state, std::size_t size) noexcept;
template void free_exception(core_state& state, void* object) noexcept;
template record* make_dependent(core_state& state, record* primary,
                                unwind::exception_cleanup cleanup) noexcept;
template ref_outcome add_ref(core_state& state, record* primary) noexcept;
template unwind::exception_header* prepare_throw(core_state& state, void* object, const void* type,
                                                 destructor destroy,
                                                 unwind::exception_cleanup cleanup) noexcept;
template std::optional<void*> begin_catch(core_state& state,
                                          unwind::exception_header* header) noexcept;
template void end_catch(core_state& state) noexcept;
template unwind::exception_header* prepare_rethrow(core_state& state) noexcept;
template record* current(const core_state& state) noexcept;
template class basic_exception_pool<5>;
template void* allocate_exception(basic_core_state<5>& state, std::size_t size) noexcept;
template void free_exception(basic_core_state<5>& state, void* object) noexcept;
template record* make_dependent(basic_core_state<5>& state, record* primary,
                                unwind::exception_cleanup cleanup) noexcept;
template ref_outcome add_ref(basic_core_state<5>& state, record* primary) noexcept;
template ref_outcome release(basic_core_state<5>& state, record* primary) noexcept;
template unwind::exception_header* prepare_throw(basic_core_state<5>& state, void* object,
                                                 const void* type, destructor destroy,
                                                 unwind::exception_cleanup cleanup) noexcept;
template std::optional<void*> begin_catch(basic_core_state<5>& state,
                                          unwind::exception_header* header) noexcept;
template void end_catch(basic_core_state<5>& state) noexcept;
template unwind::exception_header* prepare_rethrow(basic_core_state<5>& state) noexcept;
template record* current(const basic_core_state<5>& state) noexcept;
} // namespace vtr::cxxabi
