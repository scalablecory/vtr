// __cxa_throw, and the line of an exception that nobody caught (uncaught.hpp). They share
// an object of their own: an image links it when something in it throws, and only then finds
// its platform's std::terminate a vtr_print_exception to call. In abi.cpp it would be in
// every image with a noexcept function, whose calls of std::terminate Clang makes through
// __cxa_begin_catch, and would bring the walk through the type-info classes with it.
#include <exception>
#include <typeinfo>

#include <vtr/cxxabi/abi.hpp>
#include <vtr/cxxabi/uncaught.hpp>

namespace __cxxabiv1 {

extern "C" void __cxa_throw(void* object, std::type_info* type, void (*destroy)(void*)) {
  vtr::cxxabi::core_state& state = vtr::cxxabi::this_core_state();
  vtr::unwind::exception_header* header =
      vtr::cxxabi::prepare_throw(state, object, type, destroy, &vtr::cxxabi::native_cleanup);
  (void)_Unwind_RaiseException(header);
  vtr::cxxabi::unhandled(state, header);
}

} // namespace __cxxabiv1

extern "C" VTR_CXXABI_SMALL void vtr_print_exception(vtr::cxxabi::put_char out) noexcept {
  static constinit bool printing = false; // what() below may itself end in std::terminate
  vtr::cxxabi::record* const r = vtr::cxxabi::current(vtr::cxxabi::this_core_state());
  if (r == nullptr || printing)
    return;
  printing = true;
  const auto* type = static_cast<const std::type_info*>(r->type);
  void* object = vtr::cxxabi::object_of(r);
  constexpr unsigned outermost = 1; // __do_catch: not inside a pointer's type
  vtr::cxxabi::put("uncaught ", out);
  vtr::cxxabi::put(type->name(), out);
  if (typeid(std::exception).__do_catch(type, &object, outermost)) {
    vtr::cxxabi::put(": ", out);
    vtr::cxxabi::put(static_cast<const std::exception*>(object)->what(), out);
  }
  out('\n');
}
