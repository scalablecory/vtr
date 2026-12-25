// The out-of-line members the standard library's headers declare for exceptions
// (abi.hpp): the standard exception classes' destructors and `what()` (whose definitions
// here also emit their vtables and type-infos: compiled with RTTI), `std::exception_ptr`'s
// reference counting over the per-core state, `std::current_exception`,
// `std::rethrow_exception` and `std::uncaught_exceptions`.
//
// The libstdc++ helpers `std::__throw_*` are not here: in a freestanding build its headers
// define them inline as `std::__terminate()`, so code using them refers to nothing out of
// line.
#include <exception>
#include <new>
#include <typeinfo>

#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/abi.hpp>

namespace std {

exception::~exception() noexcept = default;
const char* exception::what() const noexcept { return "std::exception"; }

bad_exception::~bad_exception() noexcept = default;
const char* bad_exception::what() const noexcept { return "std::bad_exception"; }

bad_alloc::~bad_alloc() noexcept = default;
const char* bad_alloc::what() const noexcept { return "std::bad_alloc"; }

bad_array_new_length::~bad_array_new_length() noexcept = default;
const char* bad_array_new_length::what() const noexcept { return "std::bad_array_new_length"; }

bad_cast::~bad_cast() noexcept = default;
const char* bad_cast::what() const noexcept { return "std::bad_cast"; }

bad_typeid::~bad_typeid() noexcept = default;
const char* bad_typeid::what() const noexcept { return "std::bad_typeid"; }

int uncaught_exceptions() noexcept {
  return static_cast<int>(vtr::cxxabi::this_core_state().uncaught);
}
bool uncaught_exception() noexcept { return vtr::cxxabi::this_core_state().uncaught != 0; }

namespace __exception_ptr {

// A reference to the exception's primary record, which must be this core's (R6: an
// exception_ptr does not cross cores; the counts are not atomic).
exception_ptr::exception_ptr(void* object) noexcept : _M_exception_object(object) { _M_addref(); }

void exception_ptr::_M_addref() noexcept {
  if (_M_exception_object != nullptr &&
      vtr::cxxabi::add_ref(vtr::cxxabi::this_core_state(),
                           vtr::cxxabi::record_of(_M_exception_object)) ==
          vtr::cxxabi::ref_outcome::wrong_core) {
    vtr::panic("an exception_ptr copied on another core");
  }
}

void exception_ptr::_M_release() noexcept {
  if (_M_exception_object != nullptr &&
      vtr::cxxabi::release(vtr::cxxabi::this_core_state(),
                           vtr::cxxabi::record_of(_M_exception_object)) ==
          vtr::cxxabi::ref_outcome::wrong_core) {
    vtr::panic("an exception_ptr released on another core");
  }
}

void* exception_ptr::_M_get() const noexcept { return _M_exception_object; }

const std::type_info* exception_ptr::__cxa_exception_type() const noexcept {
  if (_M_exception_object == nullptr) {
    return nullptr;
  }
  return static_cast<const std::type_info*>(vtr::cxxabi::record_of(_M_exception_object)->type);
}

} // namespace __exception_ptr

exception_ptr current_exception() noexcept {
  vtr::cxxabi::record* r = vtr::cxxabi::current(vtr::cxxabi::this_core_state());
  return r == nullptr ? exception_ptr() : exception_ptr(vtr::cxxabi::object_of(r));
}

// Throws the exception `ptr` holds again through a dependent record, so each throw has
// its own unwind header while the object is shared (Itanium 2.4.3's dependent exception).
void rethrow_exception(exception_ptr ptr) {
  vtr::cxxabi::core_state& state = vtr::cxxabi::this_core_state();
  void* object = ptr._M_get();
  if (object == nullptr) {
    vtr::panic("std::rethrow_exception of a null exception_ptr");
  }
  vtr::cxxabi::record* primary = vtr::cxxabi::record_of(object);
  if (primary->core != state.core) {
    vtr::panic("an exception_ptr rethrown on another core");
  }
  vtr::cxxabi::record* dependent =
      vtr::cxxabi::make_dependent(state, primary, &vtr::cxxabi::native_cleanup);
  if (dependent == nullptr) {
    vtr::panic("no memory to rethrow an exception, and every slot is taken");
  }
  (void)_Unwind_RaiseException(&dependent->unwind);
  vtr::cxxabi::unhandled(state, &dependent->unwind);
}

} // namespace std
