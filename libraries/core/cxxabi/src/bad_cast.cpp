// `__cxa_bad_cast`, `__cxa_bad_typeid` and `__cxa_throw_bad_array_new_length`
// (type_info.hpp): the throws compiled code calls for a failed `dynamic_cast` to a
// reference, for `typeid` of the object a null pointer points to, and for a `new[]` whose
// element count is negative or too large.
#include <new>
#include <typeinfo>

#include <vtr/cxxabi/type_info.hpp>

namespace __cxxabiv1 {

extern "C" void __cxa_bad_cast() { throw std::bad_cast(); }
extern "C" void __cxa_bad_typeid() { throw std::bad_typeid(); }
extern "C" void __cxa_throw_bad_array_new_length() { throw std::bad_array_new_length(); }

} // namespace __cxxabiv1
